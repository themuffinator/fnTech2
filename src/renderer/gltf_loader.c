/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-20: Clean-room glTF 2.0 (.gltf / .glb) static & skeletal replacement
 * model parser with rigorous bounds & malformed-input validation.
 */

#include "renderer/gltf_loader.h"
#include "renderer/material.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/common.h"
#include "common/files.h"
#endif

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define R_GLTF_MAX_JSON_DEPTH   32
#define R_GLTF_MAX_BUFFERS      16
#define R_GLTF_MAX_VIEWS        256
#define R_GLTF_MAX_ACCESSORS    512
#define R_GLTF_MAX_NODES        512
#define R_GLTF_MAX_IMAGES       128
#define R_GLTF_MAX_TEXTURES     128
#define R_GLTF_MAX_VERTICES     262144u
#define R_GLTF_MAX_INDICES      1048576u

typedef struct {
    const char *start;
    size_t      len;
} r_jslice_t;

typedef struct {
    size_t byte_length;
    byte  *owned_data;
    const byte *data;
} r_gltf_buf_t;

typedef struct {
    int    buffer;
    size_t byte_offset;
    size_t byte_length;
    size_t byte_stride;
} r_gltf_view_t;

typedef struct {
    int    buffer_view;
    size_t byte_offset;
    int    component_type; /* 5121=U8, 5123=U16, 5125=U32, 5126=F32 */
    int    num_comps;      /* 1,2,3,4,16 */
    uint32_t count;
} r_gltf_accessor_t;

typedef struct {
    char       name[64];
    int        parent;
    int        mesh_index;
    int        camera_index;
    int        light_index;
    vec3_t     t;
    vec4_t     r;
    vec3_t     s;
    int        children[64];
    int        num_children;
    r_jslice_t inst_attrs; /* EXT_mesh_gpu_instancing attributes slice */
} r_gltf_node_t;

static uint32_t r_gltf_read_u32_le(const byte *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t r_gltf_read_u16_le(const byte *p)
{
    return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
}

static float r_gltf_read_f32_le(const byte *p)
{
    uint32_t u = r_gltf_read_u32_le(p);
    float f = 0.0f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static void r_j_skip_ws(const char **pp, const char *end)
{
    const char *p = *pp;
    while (p < end && ((unsigned char)*p <= ' ')) {
        p++;
    }
    *pp = p;
}

static bool r_j_parse_string(const char **pp, const char *end, char *out, size_t out_size)
{
    r_j_skip_ws(pp, end);
    const char *p = *pp;
    if (p >= end || *p != '"') {
        return false;
    }
    p++;
    size_t len = 0;
    while (p < end && *p != '"') {
        char ch = *p++;
        if (ch == '\\') {
            if (p >= end) {
                return false;
            }
            char esc = *p++;
            switch (esc) {
            case '"':  ch = '"';  break;
            case '\\': ch = '\\'; break;
            case '/':  ch = '/';  break;
            case 'b':  ch = '\b'; break;
            case 'f':  ch = '\f'; break;
            case 'n':  ch = '\n'; break;
            case 'r':  ch = '\r'; break;
            case 't':  ch = '\t'; break;
            case 'u': {
                if (end - p < 4) {
                    return false;
                }
                unsigned int code = 0;
                for (int i = 0; i < 4; ++i) {
                    unsigned char hc = (unsigned char)p[i];
                    unsigned int hv;
                    if (hc >= '0' && hc <= '9')      hv = (unsigned int)(hc - '0');
                    else if (hc >= 'a' && hc <= 'f') hv = (unsigned int)(hc - 'a' + 10);
                    else if (hc >= 'A' && hc <= 'F') hv = (unsigned int)(hc - 'A' + 10);
                    else return false;
                    code = (code << 4) | hv;
                }
                p += 4;
                ch = (code >= 0x20u && code < 0x7Fu) ? (char)code : '?';
                break;
            }
            default:
                return false;
            }
        }
        if (out && out_size && len + 1 < out_size) {
            out[len++] = ch;
        }
    }
    if (p >= end || *p != '"') {
        return false;
    }
    if (out && out_size) {
        out[len] = '\0';
    }
    *pp = p + 1;
    return true;
}

static bool r_j_skip_value(const char **pp, const char *end, int depth)
{
    if (depth > R_GLTF_MAX_JSON_DEPTH) {
        return false;
    }
    r_j_skip_ws(pp, end);
    const char *p = *pp;
    if (p >= end) {
        return false;
    }
    if (*p == '"') {
        return r_j_parse_string(pp, end, NULL, 0);
    }
    if (*p == '{' || *p == '[') {
        const char open = *p++;
        const char close = (open == '{') ? '}' : ']';
        r_j_skip_ws(&p, end);
        if (p < end && *p == close) {
            *pp = p + 1;
            return true;
        }
        while (p < end) {
            if (open == '{') {
                if (!r_j_parse_string(&p, end, NULL, 0)) {
                    return false;
                }
                r_j_skip_ws(&p, end);
                if (p >= end || *p != ':') {
                    return false;
                }
                p++;
            }
            if (!r_j_skip_value(&p, end, depth + 1)) {
                return false;
            }
            r_j_skip_ws(&p, end);
            if (p >= end) {
                return false;
            }
            if (*p == ',') {
                p++;
                continue;
            }
            if (*p == close) {
                *pp = p + 1;
                return true;
            }
            return false;
        }
        return false;
    }
    /* Primitive: number, true, false, null */
    const char *start = p;
    while (p < end && *p != ',' && *p != '}' && *p != ']' && (unsigned char)*p > ' ') {
        p++;
    }
    if (p == start) {
        return false;
    }
    *pp = p;
    return true;
}

static bool r_j_find_key(const char *obj_start, const char *obj_end,
                         const char *target_key, r_jslice_t *out_val)
{
    const char *p = obj_start;
    r_j_skip_ws(&p, obj_end);
    if (p >= obj_end || *p != '{') {
        return false;
    }
    p++;
    while (p < obj_end) {
        r_j_skip_ws(&p, obj_end);
        if (p >= obj_end || *p == '}') {
            return false;
        }
        char key[128];
        if (!r_j_parse_string(&p, obj_end, key, sizeof(key))) {
            return false;
        }
        r_j_skip_ws(&p, obj_end);
        if (p >= obj_end || *p != ':') {
            return false;
        }
        p++;
        r_j_skip_ws(&p, obj_end);
        const char *vs = p;
        if (!r_j_skip_value(&p, obj_end, 1)) {
            return false;
        }
        if (!strcmp(key, target_key)) {
            out_val->start = vs;
            out_val->len = (size_t)(p - vs);
            return true;
        }
        r_j_skip_ws(&p, obj_end);
        if (p < obj_end && *p == ',') {
            p++;
        } else {
            break;
        }
    }
    return false;
}

typedef struct {
    r_jslice_t asset;
    r_jslice_t buffers;
    r_jslice_t buffer_views;
    r_jslice_t accessors;
    r_jslice_t images;
    r_jslice_t textures;
    r_jslice_t materials;
    r_jslice_t nodes;
    r_jslice_t skins;
    r_jslice_t meshes;
    r_jslice_t animations;
    r_jslice_t extensions;
    r_jslice_t extras;
} r_gltf_root_keys_t;

/* Single-pass root JSON validator + top-level key indexer: validates the full
 * root object well-formedness & nesting depth while capturing every top-level
 * glTF section slice in O(N), replacing the whole-file pre-pass and 11 repeated
 * root rescans. */
static bool r_gltf_scan_root_object(const char *obj_start, const char *obj_end,
                                    r_gltf_root_keys_t *out)
{
    memset(out, 0, sizeof(*out));
    const char *p = obj_start;
    r_j_skip_ws(&p, obj_end);
    if (p >= obj_end || *p != '{') {
        return false;
    }
    p++;
    r_j_skip_ws(&p, obj_end);
    if (p < obj_end && *p == '}') {
        return true;
    }
    while (p < obj_end) {
        char key[64];
        if (!r_j_parse_string(&p, obj_end, key, sizeof(key))) {
            return false;
        }
        r_j_skip_ws(&p, obj_end);
        if (p >= obj_end || *p != ':') {
            return false;
        }
        p++;
        r_j_skip_ws(&p, obj_end);
        const char *vs = p;
        if (!r_j_skip_value(&p, obj_end, 1)) {
            return false;
        }
        r_jslice_t sl = { vs, (size_t)(p - vs) };
        switch (key[0]) {
        case 'a':
            if (!strcmp(key, "asset") && !out->asset.start) out->asset = sl;
            else if (!strcmp(key, "accessors") && !out->accessors.start) out->accessors = sl;
            else if (!strcmp(key, "animations") && !out->animations.start) out->animations = sl;
            break;
        case 'b':
            if (!strcmp(key, "buffers") && !out->buffers.start) out->buffers = sl;
            else if (!strcmp(key, "bufferViews") && !out->buffer_views.start) out->buffer_views = sl;
            break;
        case 'e':
            if (!strcmp(key, "extensions") && !out->extensions.start) out->extensions = sl;
            else if (!strcmp(key, "extras") && !out->extras.start) out->extras = sl;
            break;
        case 'i':
            if (!strcmp(key, "images") && !out->images.start) out->images = sl;
            break;
        case 'm':
            if (!strcmp(key, "materials") && !out->materials.start) out->materials = sl;
            else if (!strcmp(key, "meshes") && !out->meshes.start) out->meshes = sl;
            break;
        case 'n':
            if (!strcmp(key, "nodes") && !out->nodes.start) out->nodes = sl;
            break;
        case 's':
            if (!strcmp(key, "skins") && !out->skins.start) out->skins = sl;
            break;
        case 't':
            if (!strcmp(key, "textures") && !out->textures.start) out->textures = sl;
            break;
        default:
            break;
        }
        r_j_skip_ws(&p, obj_end);
        if (p < obj_end && *p == ',') {
            p++;
            r_j_skip_ws(&p, obj_end);
        } else if (p < obj_end && *p == '}') {
            return true;
        } else {
            return false;
        }
    }
    return false;
}

static bool r_j_slice_to_int(r_jslice_t s, int *out)
{
    if (!s.start || !s.len || s.len >= 32) {
        return false;
    }
    char tmp[32];
    memcpy(tmp, s.start, s.len);
    tmp[s.len] = '\0';
    errno = 0;
    char *ep = NULL;
    long v = strtol(tmp, &ep, 10);
    if (!ep || ep == tmp || *ep != '\0' || errno == ERANGE || v < INT_MIN || v > INT_MAX) {
        return false;
    }
    *out = (int)v;
    return true;
}

static bool r_j_slice_to_float(r_jslice_t s, float *out)
{
    if (!s.start || !s.len || s.len >= 48) {
        return false;
    }
    char tmp[48];
    memcpy(tmp, s.start, s.len);
    tmp[s.len] = '\0';
    errno = 0;
    char *ep = NULL;
    float v = strtof(tmp, &ep);
    if (!ep || ep == tmp || *ep != '\0' || errno == ERANGE || !isfinite(v)) {
        return false;
    }
    *out = v;
    return true;
}

static bool r_j_slice_to_bool(r_jslice_t s, bool *out)
{
    if (!s.start || !s.len || !out) {
        return false;
    }
    if (s.len == 4u && !memcmp(s.start, "true", 4u)) {
        *out = true;
        return true;
    }
    if (s.len == 5u && !memcmp(s.start, "false", 5u)) {
        *out = false;
        return true;
    }
    return false;
}

static bool r_j_slice_to_string(r_jslice_t s, char *out, size_t out_size)
{
    const char *p = s.start;
    return r_j_parse_string(&p, s.start + s.len, out, out_size);
}

static int r_j_parse_float_array(r_jslice_t s, float *out, int max_n)
{
    const char *p = s.start;
    const char *end = s.start + s.len;
    r_j_skip_ws(&p, end);
    if (p >= end || *p != '[') {
        return 0;
    }
    p++;
    int n = 0;
    while (p < end && n < max_n) {
        r_j_skip_ws(&p, end);
        if (p >= end || *p == ']') {
            break;
        }
        const char *vs = p;
        if (!r_j_skip_value(&p, end, 1)) {
            break;
        }
        r_jslice_t elem = { vs, (size_t)(p - vs) };
        float f = 0.0f;
        if (r_j_slice_to_float(elem, &f)) {
            out[n++] = f;
        }
        r_j_skip_ws(&p, end);
        if (p < end && *p == ',') {
            p++;
        }
    }
    return n;
}

static int r_j_iter_array(r_jslice_t arr, r_jslice_t *out_elems, int max_elems)
{
    if (max_elems < 0) {
        return -1;
    }
    const char *p = arr.start;
    const char *end = arr.start + arr.len;
    r_j_skip_ws(&p, end);
    if (p >= end || *p != '[') {
        return -1;
    }
    p++;
    r_j_skip_ws(&p, end);
    if (p >= end) {
        return -1;
    }
    if (*p == ']') {
        return 0;
    }
    int n = 0;
    while (p < end) {
        r_j_skip_ws(&p, end);
        if (p >= end || *p == ']') {
            return -1; /* reject trailing comma or truncated array */
        }
        const char *vs = p;
        if (!r_j_skip_value(&p, end, 1)) {
            return -1;
        }
        if (n < max_elems) {
            out_elems[n].start = vs;
            out_elems[n].len = (size_t)(p - vs);
        }
        n++;
        r_j_skip_ws(&p, end);
        if (p < end && *p == ',') {
            p++;
        } else if (p < end && *p == ']') {
            return min(n, max_elems);
        } else {
            return -1;
        }
    }
    return -1;
}

static byte *r_gltf_decode_base64(const char *b64, size_t *out_len)
{
    if (!b64 || !out_len) {
        return NULL;
    }
    size_t in_len = strlen(b64);
    if (in_len > (SIZE_MAX - 8u) / 3u) {
        return NULL;
    }
    size_t max_out = (in_len / 4u) * 3u + 4u;
    byte *out = (byte *)malloc(max_out);
    if (!out) {
        return NULL;
    }
    uint32_t acc = 0;
    int bits = 0;
    size_t written = 0;
    for (size_t i = 0; i < in_len; ++i) {
        unsigned char c = (unsigned char)b64[i];
        if (c == '=') {
            break;
        }
        int val = -1;
        if (c >= 'A' && c <= 'Z')      val = c - 'A';
        else if (c >= 'a' && c <= 'z') val = c - 'a' + 26;
        else if (c >= '0' && c <= '9') val = c - '0' + 52;
        else if (c == '+')             val = 62;
        else if (c == '/')             val = 63;
        else if (c == '\\' && i + 1u < in_len && b64[i + 1u] == '/') continue;
        else if (c <= ' ')             continue;
        else {
            free(out);
            return NULL;
        }
        acc = (acc << 6) | (uint32_t)val;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (written >= max_out) {
                free(out);
                return NULL;
            }
            out[written++] = (byte)((acc >> bits) & 0xFFu);
        }
    }
    *out_len = written;
    return out;
}

static size_t r_gltf_comp_size(int comp_type)
{
    switch (comp_type) {
    case 5120: case 5121: return 1u;
    case 5122: case 5123: return 2u;
    case 5125: case 5126: return 4u;
    default:              return 0u;
    }
}

static bool r_gltf_accessor_ptr(const r_gltf_accessor_t *acc,
                                const r_gltf_view_t *views, int num_views,
                                const r_gltf_buf_t *bufs, int num_bufs,
                                const byte **out_ptr, size_t *out_stride)
{
    if (!acc || acc->buffer_view < 0 || acc->buffer_view >= num_views) {
        return false;
    }
    const r_gltf_view_t *v = &views[acc->buffer_view];
    if (v->buffer < 0 || v->buffer >= num_bufs || !bufs[v->buffer].data) {
        return false;
    }
    const size_t csz = r_gltf_comp_size(acc->component_type);
    if (csz == 0 || acc->num_comps <= 0) {
        return false;
    }
    const size_t elem_size = csz * (size_t)acc->num_comps;
    const size_t stride = v->byte_stride ? v->byte_stride : elem_size;
    if (stride < elem_size) {
        return false;
    }
    /* Strict overflow-safe bounds check */
    if (acc->byte_offset > v->byte_length) {
        return false;
    }
    if (v->byte_offset > bufs[v->buffer].byte_length ||
        v->byte_length > bufs[v->buffer].byte_length - v->byte_offset) {
        return false;
    }
    if (acc->count > 0) {
        size_t avail = v->byte_length - acc->byte_offset;
        if (elem_size > avail || (size_t)(acc->count - 1u) > (avail - elem_size) / stride) {
            return false;
        }
    }
    *out_ptr = bufs[v->buffer].data + v->byte_offset + acc->byte_offset;
    *out_stride = stride;
    return true;
}

static int r_gltf_type_comps(const char *t)
{
    if (!strcmp(t, "SCALAR")) return 1;
    if (!strcmp(t, "VEC2"))   return 2;
    if (!strcmp(t, "VEC3"))   return 3;
    if (!strcmp(t, "VEC4"))   return 4;
    if (!strcmp(t, "MAT4"))   return 16;
    return 0;
}

bool R_Gltf_LoadFromMemory(const byte *data, size_t size,
                           const byte *opt_bin, size_t opt_bin_size,
                           const char *source_name,
                           r_gltf_model_t *out_model)
{
    if (!data || size < 12 || !out_model) {
        return false;
    }
    memset(out_model, 0, sizeof(*out_model));
    if (source_name) {
        Q_strlcpy(out_model->source_path, source_name, sizeof(out_model->source_path));
    }

    const char *json_ptr = NULL;
    size_t      json_len = 0;
    const byte *glb_bin = opt_bin;
    size_t      glb_bin_len = opt_bin_size;

    /* Detect .glb binary container vs raw .gltf JSON */
    if (r_gltf_read_u32_le(data) == R_GLTF_MAGIC) {
        uint32_t ver = r_gltf_read_u32_le(data + 4);
        uint32_t total_len = r_gltf_read_u32_le(data + 8);
        if (ver != R_GLTF_VERSION || total_len > size || total_len < 20) {
            return false;
        }
        size_t pos = 12;
        while (pos + 8 <= total_len) {
            uint32_t clen = r_gltf_read_u32_le(data + pos);
            uint32_t ctype = r_gltf_read_u32_le(data + pos + 4);
            pos += 8;
            if (clen > total_len - pos) {
                return false;
            }
            if (ctype == R_GLTF_CHUNK_JSON && !json_ptr) {
                json_ptr = (const char *)(data + pos);
                json_len = clen;
            } else if (ctype == R_GLTF_CHUNK_BIN && !glb_bin) {
                glb_bin = data + pos;
                glb_bin_len = clen;
            }
            pos += clen;
        }
        if (!json_ptr || json_len == 0) {
            return false;
        }
    } else {
        json_ptr = (const char *)data;
        json_len = size;
    }

    const char *j_end = json_ptr + json_len;
    /* Single-pass root JSON object validation & top-level section indexing */
    r_gltf_root_keys_t root;
    if (!r_gltf_scan_root_object(json_ptr, j_end, &root)) {
        return false;
    }

    /* Require valid glTF 2.x asset header */
    r_jslice_t ver_sl;
    if (!root.asset.start ||
        !r_j_find_key(root.asset.start, root.asset.start + root.asset.len, "version", &ver_sl)) {
        return false;
    }
    char ver_str[16] = { 0 };
    if (!r_j_slice_to_string(ver_sl, ver_str, sizeof(ver_str)) || ver_str[0] != '2') {
        return false;
    }

    r_gltf_buf_t      *bufs = (r_gltf_buf_t *)calloc(R_GLTF_MAX_BUFFERS, sizeof(r_gltf_buf_t));
    r_gltf_view_t     *views = (r_gltf_view_t *)calloc(R_GLTF_MAX_VIEWS, sizeof(r_gltf_view_t));
    r_gltf_accessor_t *accs = (r_gltf_accessor_t *)calloc(R_GLTF_MAX_ACCESSORS, sizeof(r_gltf_accessor_t));
    r_gltf_node_t     *nodes = (r_gltf_node_t *)calloc(R_GLTF_MAX_NODES, sizeof(r_gltf_node_t));
    r_jslice_t        *tmp_arr = (r_jslice_t *)malloc(R_GLTF_MAX_ACCESSORS * sizeof(r_jslice_t));
    r_jslice_t        *meshes_arr = NULL;
    r_jslice_t        *prims_arr = NULL;
    char             (*img_uris)[MAX_QPATH] = (char (*)[MAX_QPATH])calloc(R_GLTF_MAX_IMAGES, MAX_QPATH);
    int               *tex_src = (int *)malloc(R_GLTF_MAX_TEXTURES * sizeof(int));

    if (!bufs || !views || !accs || !nodes || !tmp_arr || !img_uris || !tex_src) {
        free(bufs); free(views); free(accs); free(nodes); free(tmp_arr); free(img_uris); free(tex_src);
        return false;
    }
    for (int i = 0; i < R_GLTF_MAX_TEXTURES; ++i) {
        tex_src[i] = -1;
    }

    int num_bufs = 0, num_views = 0, num_accs = 0, num_nodes = 0, num_imgs = 0, num_texs = 0;
    bool ok = false;

    /* 1. Buffers */
    if (root.buffers.start) {
        int n = r_j_iter_array(root.buffers, tmp_arr, R_GLTF_MAX_BUFFERS);
        if (n < 0) goto cleanup;
        num_bufs = n;
        for (int i = 0; i < num_bufs; ++i) {
            r_jslice_t bl_sl, uri_sl;
            int bl = 0;
            if (!r_j_find_key(tmp_arr[i].start, tmp_arr[i].start + tmp_arr[i].len, "byteLength", &bl_sl) ||
                !r_j_slice_to_int(bl_sl, &bl) || bl <= 0) {
                goto cleanup;
            }
            bufs[i].byte_length = (size_t)bl;
            if (r_j_find_key(tmp_arr[i].start, tmp_arr[i].start + tmp_arr[i].len, "uri", &uri_sl)) {
                /* Support embedded data:application/octet-stream;base64,... */
                const char *u_start = uri_sl.start;
                const char *u_end = uri_sl.start + uri_sl.len;
                r_j_skip_ws(&u_start, u_end);
                if (u_start < u_end && *u_start == '"') u_start++;
                if (u_end > u_start && u_end[-1] == '"') u_end--;
                const char *comma = memchr(u_start, ',', (size_t)(u_end - u_start));
                if (comma && (size_t)(comma - u_start) >= 12 &&
                    !Q_strncasecmp(u_start, "data:", 5)) {
                    size_t b64_len = (size_t)(u_end - (comma + 1));
                    char *b64_copy = (char *)malloc(b64_len + 1u);
                    if (!b64_copy) {
                        goto cleanup;
                    }
                    memcpy(b64_copy, comma + 1, b64_len);
                    b64_copy[b64_len] = '\0';
                    size_t dec_len = 0;
                    byte *dec = r_gltf_decode_base64(b64_copy, &dec_len);
                    free(b64_copy);
                    if (dec && dec_len >= bufs[i].byte_length) {
                        bufs[i].owned_data = dec;
                        bufs[i].data = dec;
                    } else {
                        free(dec);
                        goto cleanup;
                    }
                } else if (i == 0 && glb_bin && glb_bin_len >= bufs[i].byte_length) {
                    bufs[i].data = glb_bin;
                } else {
                    goto cleanup;
                }
            } else if (i == 0 && glb_bin && glb_bin_len >= bufs[i].byte_length) {
                bufs[i].data = glb_bin;
            } else {
                goto cleanup;
            }
        }
    }

    /* 2. BufferViews */
    if (root.buffer_views.start) {
        int n = r_j_iter_array(root.buffer_views, tmp_arr, R_GLTF_MAX_VIEWS);
        if (n < 0) goto cleanup;
        num_views = n;
        for (int i = 0; i < num_views; ++i) {
            r_jslice_t f;
            int bi = -1, bo = 0, bl = 0, bs = 0;
            const char *s0 = tmp_arr[i].start, *s1 = s0 + tmp_arr[i].len;
            if (!r_j_find_key(s0, s1, "buffer", &f) || !r_j_slice_to_int(f, &bi) ||
                !r_j_find_key(s0, s1, "byteLength", &f) || !r_j_slice_to_int(f, &bl) ||
                bi < 0 || bl <= 0) {
                goto cleanup;
            }
            if (r_j_find_key(s0, s1, "byteOffset", &f)) {
                if (!r_j_slice_to_int(f, &bo) || bo < 0) goto cleanup;
            }
            if (r_j_find_key(s0, s1, "byteStride", &f)) {
                if (!r_j_slice_to_int(f, &bs) || bs < 0) goto cleanup;
            }
            views[i].buffer = bi;
            views[i].byte_offset = (size_t)bo;
            views[i].byte_length = (size_t)bl;
            views[i].byte_stride = (size_t)bs;
        }
    }

    /* 3. Accessors */
    if (root.accessors.start) {
        int n = r_j_iter_array(root.accessors, tmp_arr, R_GLTF_MAX_ACCESSORS);
        if (n < 0) goto cleanup;
        num_accs = n;
        for (int i = 0; i < num_accs; ++i) {
            r_jslice_t f;
            int bv = -1, bo = 0, ct = 0, cnt = 0;
            char tstr[16] = { 0 };
            const char *s0 = tmp_arr[i].start, *s1 = s0 + tmp_arr[i].len;
            if (!r_j_find_key(s0, s1, "componentType", &f) || !r_j_slice_to_int(f, &ct) ||
                !r_j_find_key(s0, s1, "count", &f) || !r_j_slice_to_int(f, &cnt) ||
                !r_j_find_key(s0, s1, "type", &f) || !r_j_slice_to_string(f, tstr, sizeof(tstr)) ||
                cnt < 0) {
                goto cleanup;
            }
            if (r_j_find_key(s0, s1, "bufferView", &f)) {
                if (!r_j_slice_to_int(f, &bv)) goto cleanup;
            }
            if (r_j_find_key(s0, s1, "byteOffset", &f)) {
                if (!r_j_slice_to_int(f, &bo) || bo < 0) goto cleanup;
            }
            accs[i].buffer_view = bv;
            accs[i].byte_offset = (size_t)bo;
            accs[i].component_type = ct;
            accs[i].num_comps = r_gltf_type_comps(tstr);
            accs[i].count = (uint32_t)cnt;
            if (accs[i].num_comps == 0) {
                goto cleanup;
            }
        }
    }

    /* 4. Images & Textures (external URIs + embedded GLB bufferView / data: images) */
    int img_emb_idx[R_GLTF_MAX_IMAGES];
    for (int i = 0; i < R_GLTF_MAX_IMAGES; ++i) img_emb_idx[i] = -1;
    if (root.images.start) {
        int n = r_j_iter_array(root.images, tmp_arr, R_GLTF_MAX_IMAGES);
        if (n < 0) goto cleanup;
        if (n > 0) {
            num_imgs = n;
            for (int i = 0; i < num_imgs; ++i) {
                const char *s0 = tmp_arr[i].start, *s1 = s0 + tmp_arr[i].len;
                r_jslice_t u, bv_sl, mt_sl;
                char mime[32] = { 0 };
                if (r_j_find_key(s0, s1, "mimeType", &mt_sl)) {
                    r_j_slice_to_string(mt_sl, mime, sizeof(mime));
                }
                if (r_j_find_key(s0, s1, "uri", &u)) {
                    const char *u_start = u.start, *u_end = u.start + u.len;
                    r_j_skip_ws(&u_start, u_end);
                    if (u_start < u_end && *u_start == '"') u_start++;
                    if (u_end > u_start && u_end[-1] == '"') u_end--;
                    const char *comma = memchr(u_start, ',', (size_t)(u_end - u_start));
                    if (comma && (size_t)(comma - u_start) >= 12 &&
                        !Q_strncasecmp(u_start, "data:", 5)) {
                        size_t b64_len = (size_t)(u_end - (comma + 1));
                        char *b64_copy = (char *)malloc(b64_len + 1u);
                        if (!b64_copy) goto cleanup;
                        memcpy(b64_copy, comma + 1, b64_len);
                        b64_copy[b64_len] = '\0';
                        size_t dec_len = 0;
                        byte *dec = r_gltf_decode_base64(b64_copy, &dec_len);
                        free(b64_copy);
                        if (dec && dec_len > 0) {
                            if (!out_model->embedded_images) {
                                out_model->embedded_images = (r_gltf_embedded_image_t *)calloc(
                                    (size_t)num_imgs, sizeof(r_gltf_embedded_image_t));
                                if (!out_model->embedded_images) {
                                    free(dec);
                                    goto cleanup;
                                }
                            }
                            uint32_t ei = out_model->num_embedded_images++;
                            out_model->embedded_images[ei].data = dec;
                            out_model->embedded_images[ei].size = dec_len;
                            Q_strlcpy(out_model->embedded_images[ei].mime_type, mime,
                                      sizeof(out_model->embedded_images[ei].mime_type));
                            img_emb_idx[i] = (int)ei;
                        } else {
                            free(dec);
                        }
                    } else {
                        r_j_slice_to_string(u, img_uris[i], MAX_QPATH);
                    }
                } else if (r_j_find_key(s0, s1, "bufferView", &bv_sl)) {
                    int bvi = -1;
                    if (r_j_slice_to_int(bv_sl, &bvi) && bvi >= 0 && bvi < num_views) {
                        const r_gltf_view_t *v = &views[bvi];
                        if (v->buffer >= 0 && v->buffer < num_bufs && bufs[v->buffer].data &&
                            v->byte_length > 0 && v->byte_length <= (32u * 1024u * 1024u) &&
                            v->byte_offset <= bufs[v->buffer].byte_length &&
                            v->byte_length <= bufs[v->buffer].byte_length - v->byte_offset) {
                            if (!out_model->embedded_images) {
                                out_model->embedded_images = (r_gltf_embedded_image_t *)calloc(
                                    (size_t)num_imgs, sizeof(r_gltf_embedded_image_t));
                                if (!out_model->embedded_images) goto cleanup;
                            }
                            byte *copy = (byte *)malloc(v->byte_length);
                            if (!copy) goto cleanup;
                            memcpy(copy, bufs[v->buffer].data + v->byte_offset, v->byte_length);
                            uint32_t ei = out_model->num_embedded_images++;
                            out_model->embedded_images[ei].data = copy;
                            out_model->embedded_images[ei].size = v->byte_length;
                            Q_strlcpy(out_model->embedded_images[ei].mime_type, mime,
                                      sizeof(out_model->embedded_images[ei].mime_type));
                            img_emb_idx[i] = (int)ei;
                        }
                    }
                }
            }
        }
    }
    if (root.textures.start) {
        int n = r_j_iter_array(root.textures, tmp_arr, R_GLTF_MAX_TEXTURES);
        if (n < 0) goto cleanup;
        if (n > 0) {
            num_texs = n;
            for (int i = 0; i < num_texs; ++i) {
                const char *t0 = tmp_arr[i].start, *t1 = t0 + tmp_arr[i].len;
                r_jslice_t src, ext_sl, basisu_sl;
                int si = -1;
                if (r_j_find_key(t0, t1, "source", &src) &&
                    r_j_slice_to_int(src, &si) && si >= 0 && si < num_imgs) {
                    tex_src[i] = si;
                } else if (r_j_find_key(t0, t1, "extensions", &ext_sl) &&
                           r_j_find_key(ext_sl.start, ext_sl.start + ext_sl.len,
                                        "KHR_texture_basisu", &basisu_sl) &&
                           r_j_find_key(basisu_sl.start, basisu_sl.start + basisu_sl.len,
                                        "source", &src) &&
                           r_j_slice_to_int(src, &si) && si >= 0 && si < num_imgs) {
                    tex_src[i] = si;
                }
            }
        }
    }

    /* 4b. Root extras.fntech2_sky (embedded 3D portal sky descriptor) */
    if (root.extras.start) {
        r_jslice_t sky_sl;
        if (r_j_find_key(root.extras.start, root.extras.start + root.extras.len,
                         "fntech2_sky", &sky_sl) &&
            sky_sl.len > 0 && sky_sl.len <= R_GLTF_MAX_SKY_EXTRAS_BYTES) {
            out_model->extras_sky_json = (char *)malloc(sky_sl.len + 1u);
            if (!out_model->extras_sky_json) goto cleanup;
            memcpy(out_model->extras_sky_json, sky_sl.start, sky_sl.len);
            out_model->extras_sky_json[sky_sl.len] = '\0';
        }
    }

    /* 4c. Root extensions.KHR_lights_punctual */
    if (root.extensions.start) {
        r_jslice_t khr_l, lights_sl;
        if (r_j_find_key(root.extensions.start, root.extensions.start + root.extensions.len,
                         "KHR_lights_punctual", &khr_l) &&
            r_j_find_key(khr_l.start, khr_l.start + khr_l.len, "lights", &lights_sl)) {
            int nl = r_j_iter_array(lights_sl, tmp_arr, (int)R_GLTF_MAX_LIGHTS);
            if (nl < 0) goto cleanup;
            if (nl > 0) {
                out_model->lights = (r_gltf_light_t *)calloc((size_t)nl, sizeof(r_gltf_light_t));
                if (!out_model->lights) goto cleanup;
                out_model->num_lights = (uint32_t)nl;
                for (int i = 0; i < nl; ++i) {
                    r_gltf_light_t *lt = &out_model->lights[i];
                    VectorSet(lt->color, 1.0f, 1.0f, 1.0f);
                    lt->intensity = 1.0f;
                    lt->kind = R_GLTF_LIGHT_POINT;
                    lt->inner_cone_cos = 1.0f;
                    lt->outer_cone_cos = cosf((float)M_PI * 0.25f);
                    const char *l0 = tmp_arr[i].start, *l1 = l0 + tmp_arr[i].len;
                    r_jslice_t lf, spot_sl;
                    if (r_j_find_key(l0, l1, "name", &lf)) {
                        r_j_slice_to_string(lf, lt->name, sizeof(lt->name));
                    }
                    if (r_j_find_key(l0, l1, "type", &lf)) {
                        char ltype[24] = { 0 };
                        if (r_j_slice_to_string(lf, ltype, sizeof(ltype))) {
                            if (!Q_stricmp(ltype, "directional")) lt->kind = R_GLTF_LIGHT_DIRECTIONAL;
                            else if (!Q_stricmp(ltype, "spot"))   lt->kind = R_GLTF_LIGHT_SPOT;
                            else                                  lt->kind = R_GLTF_LIGHT_POINT;
                        }
                    }
                    if (r_j_find_key(l0, l1, "color", &lf)) {
                        r_j_parse_float_array(lf, lt->color, 3);
                    }
                    if (r_j_find_key(l0, l1, "intensity", &lf)) {
                        float v = 1.0f;
                        if (r_j_slice_to_float(lf, &v) && v >= 0.0f) lt->intensity = v;
                    }
                    if (r_j_find_key(l0, l1, "range", &lf)) {
                        float v = 0.0f;
                        if (r_j_slice_to_float(lf, &v) && v >= 0.0f) lt->range = v;
                    }
                    if (r_j_find_key(l0, l1, "spot", &spot_sl)) {
                        const char *sp0 = spot_sl.start, *sp1 = sp0 + spot_sl.len;
                        float inner_a = 0.0f, outer_a = (float)M_PI * 0.25f;
                        if (r_j_find_key(sp0, sp1, "innerConeAngle", &lf))
                            r_j_slice_to_float(lf, &inner_a);
                        if (r_j_find_key(sp0, sp1, "outerConeAngle", &lf))
                            r_j_slice_to_float(lf, &outer_a);
                        inner_a = Q_clipf(inner_a, 0.0f, (float)M_PI * 0.5f);
                        outer_a = Q_clipf(outer_a, inner_a + 1e-4f, (float)M_PI * 0.5f);
                        lt->inner_cone_cos = cosf(inner_a);
                        lt->outer_cone_cos = cosf(outer_a);
                    }
                }
            }
        }
    }

    /* 5. Materials */
    if (root.materials.start) {
        int n = r_j_iter_array(root.materials, tmp_arr, R_GLTF_MAX_MATERIALS);
        if (n < 0) goto cleanup;
        if (n > 0) {
            out_model->materials = (r_gltf_material_t *)calloc((size_t)n, sizeof(r_gltf_material_t));
            if (!out_model->materials) goto cleanup;
            out_model->num_materials = (uint32_t)n;
            for (int i = 0; i < n; ++i) {
                r_gltf_material_t *m = &out_model->materials[i];
                m->base_color_factor[0] = m->base_color_factor[1] =
                m->base_color_factor[2] = m->base_color_factor[3] = 1.0f;
                m->roughness_factor = 1.0f;
                m->metallic_factor = 1.0f;
                m->emissive_strength = 1.0f;
                m->normal_scale = 1.0f;
                m->alpha_cutoff = 0.5f;
                m->uv_scale[0] = m->uv_scale[1] = 1.0f;
                m->base_color_img_idx = -1;
                m->normal_img_idx = -1;
                m->mr_img_idx = -1;
                m->occlusion_img_idx = -1;
                m->emissive_img_idx = -1;

                const char *s0 = tmp_arr[i].start, *s1 = s0 + tmp_arr[i].len;
                r_jslice_t f, sub;
                if (r_j_find_key(s0, s1, "name", &f)) {
                    r_j_slice_to_string(f, m->name, sizeof(m->name));
                }
                if (r_j_find_key(s0, s1, "emissiveFactor", &f)) {
                    r_j_parse_float_array(f, m->emissive_factor, 3);
                }
                if (r_j_find_key(s0, s1, "alphaCutoff", &f)) {
                    r_j_slice_to_float(f, &m->alpha_cutoff);
                }
                if (r_j_find_key(s0, s1, "doubleSided", &f)) {
                    r_j_slice_to_bool(f, &m->double_sided);
                }
                if (r_j_find_key(s0, s1, "alphaMode", &f)) {
                    char amode[16] = { 0 };
                    if (r_j_slice_to_string(f, amode, sizeof(amode))) {
                        if (!Q_stricmp(amode, "MASK")) {
                            m->alpha_mask = true;
                        } else if (!Q_stricmp(amode, "BLEND")) {
                            m->alpha_blend = true;
                        }
                    }
                }
                if (r_j_find_key(s0, s1, "extensions", &sub)) {
                    const char *e0 = sub.start, *e1 = e0 + sub.len;
                    r_jslice_t ef;
                    if (r_j_find_key(e0, e1, "KHR_materials_unlit", &ef)) {
                        m->unlit = true;
                    }
                    if (r_j_find_key(e0, e1, "KHR_materials_emissive_strength", &ef)) {
                        r_jslice_t es_sl;
                        float es = 1.0f;
                        if (r_j_find_key(ef.start, ef.start + ef.len, "emissiveStrength", &es_sl) &&
                            r_j_slice_to_float(es_sl, &es) && es >= 0.0f) {
                            m->emissive_strength = es;
                        }
                    }
                }
                if (r_j_find_key(s0, s1, "pbrMetallicRoughness", &sub)) {
                    const char *p0 = sub.start, *p1 = p0 + sub.len;
                    if (r_j_find_key(p0, p1, "baseColorFactor", &f)) {
                        r_j_parse_float_array(f, m->base_color_factor, 4);
                    }
                    if (r_j_find_key(p0, p1, "roughnessFactor", &f)) {
                        r_j_slice_to_float(f, &m->roughness_factor);
                    }
                    if (r_j_find_key(p0, p1, "metallicFactor", &f)) {
                        r_j_slice_to_float(f, &m->metallic_factor);
                    }
                    r_jslice_t ti, idx_sl;
                    int tid = -1;
                    if (r_j_find_key(p0, p1, "baseColorTexture", &ti)) {
                        if (r_j_find_key(ti.start, ti.start + ti.len, "index", &idx_sl) &&
                            r_j_slice_to_int(idx_sl, &tid) && tid >= 0 && tid < num_texs && tex_src[tid] >= 0) {
                            Q_strlcpy(m->base_color_uri, img_uris[tex_src[tid]], sizeof(m->base_color_uri));
                            m->base_color_img_idx = img_emb_idx[tex_src[tid]];
                        }
                        r_jslice_t text_sl, tt_sl;
                        if (r_j_find_key(ti.start, ti.start + ti.len, "extensions", &text_sl) &&
                            r_j_find_key(text_sl.start, text_sl.start + text_sl.len,
                                         "KHR_texture_transform", &tt_sl)) {
                            const char *u0 = tt_sl.start, *u1 = u0 + tt_sl.len;
                            r_jslice_t uf;
                            if (r_j_find_key(u0, u1, "offset", &uf))
                                r_j_parse_float_array(uf, m->uv_offset, 2);
                            if (r_j_find_key(u0, u1, "scale", &uf))
                                r_j_parse_float_array(uf, m->uv_scale, 2);
                            if (r_j_find_key(u0, u1, "rotation", &uf))
                                r_j_slice_to_float(uf, &m->uv_rotation);
                            m->has_uv_transform = true;
                        }
                    }
                    if (r_j_find_key(p0, p1, "metallicRoughnessTexture", &ti) &&
                        r_j_find_key(ti.start, ti.start + ti.len, "index", &idx_sl) &&
                        r_j_slice_to_int(idx_sl, &tid) && tid >= 0 && tid < num_texs && tex_src[tid] >= 0) {
                        Q_strlcpy(m->mr_uri, img_uris[tex_src[tid]], sizeof(m->mr_uri));
                        m->mr_img_idx = img_emb_idx[tex_src[tid]];
                    }
                }
                {
                    r_jslice_t ti, idx_sl, sc_sl;
                    int tid = -1;
                    if (r_j_find_key(s0, s1, "normalTexture", &ti)) {
                        if (r_j_find_key(ti.start, ti.start + ti.len, "scale", &sc_sl)) {
                            r_j_slice_to_float(sc_sl, &m->normal_scale);
                        }
                        if (r_j_find_key(ti.start, ti.start + ti.len, "index", &idx_sl) &&
                            r_j_slice_to_int(idx_sl, &tid) && tid >= 0 && tid < num_texs && tex_src[tid] >= 0) {
                            Q_strlcpy(m->normal_uri, img_uris[tex_src[tid]], sizeof(m->normal_uri));
                            m->normal_img_idx = img_emb_idx[tex_src[tid]];
                        }
                    }
                    if (r_j_find_key(s0, s1, "occlusionTexture", &ti) &&
                        r_j_find_key(ti.start, ti.start + ti.len, "index", &idx_sl) &&
                        r_j_slice_to_int(idx_sl, &tid) && tid >= 0 && tid < num_texs && tex_src[tid] >= 0) {
                        Q_strlcpy(m->occlusion_uri, img_uris[tex_src[tid]], sizeof(m->occlusion_uri));
                        m->occlusion_img_idx = img_emb_idx[tex_src[tid]];
                    }
                    if (r_j_find_key(s0, s1, "emissiveTexture", &ti) &&
                        r_j_find_key(ti.start, ti.start + ti.len, "index", &idx_sl) &&
                        r_j_slice_to_int(idx_sl, &tid) && tid >= 0 && tid < num_texs && tex_src[tid] >= 0) {
                        Q_strlcpy(m->emissive_uri, img_uris[tex_src[tid]], sizeof(m->emissive_uri));
                        m->emissive_img_idx = img_emb_idx[tex_src[tid]];
                    }
                }
            }
        }
    }

    /* 6. Nodes & Skins (skeletal hierarchy) */
    if (root.nodes.start) {
        int n = r_j_iter_array(root.nodes, tmp_arr, R_GLTF_MAX_NODES);
        if (n < 0) goto cleanup;
        if (n > 0) {
            num_nodes = n;
            for (int i = 0; i < num_nodes; ++i) {
                nodes[i].parent = -1;
                nodes[i].mesh_index = -1;
                nodes[i].camera_index = -1;
                nodes[i].light_index = -1;
                nodes[i].r[3] = 1.0f;
                nodes[i].s[0] = nodes[i].s[1] = nodes[i].s[2] = 1.0f;
                const char *s0 = tmp_arr[i].start, *s1 = s0 + tmp_arr[i].len;
                r_jslice_t f, ext_sl;
                if (r_j_find_key(s0, s1, "name", &f)) r_j_slice_to_string(f, nodes[i].name, sizeof(nodes[i].name));
                if (r_j_find_key(s0, s1, "mesh", &f)) {
                    int mi = -1;
                    if (r_j_slice_to_int(f, &mi) && mi >= 0) nodes[i].mesh_index = mi;
                }
                if (r_j_find_key(s0, s1, "camera", &f)) {
                    int ci = -1;
                    if (r_j_slice_to_int(f, &ci) && ci >= 0) nodes[i].camera_index = ci;
                }
                if (r_j_find_key(s0, s1, "extensions", &ext_sl)) {
                    const char *e0 = ext_sl.start, *e1 = e0 + ext_sl.len;
                    r_jslice_t sub_ext, lf;
                    if (r_j_find_key(e0, e1, "KHR_lights_punctual", &sub_ext) &&
                        r_j_find_key(sub_ext.start, sub_ext.start + sub_ext.len, "light", &lf)) {
                        int li = -1;
                        if (r_j_slice_to_int(lf, &li) && li >= 0 && (uint32_t)li < out_model->num_lights) {
                            nodes[i].light_index = li;
                        }
                    }
                    if (r_j_find_key(e0, e1, "EXT_mesh_gpu_instancing", &sub_ext)) {
                        r_jslice_t ia;
                        if (r_j_find_key(sub_ext.start, sub_ext.start + sub_ext.len, "attributes", &ia)) {
                            nodes[i].inst_attrs = ia;
                        }
                    }
                }
                if (r_j_find_key(s0, s1, "matrix", &f)) {
                    float mat[16];
                    if (r_j_parse_float_array(f, mat, 16) == 16) {
                        nodes[i].t[0] = mat[12];
                        nodes[i].t[1] = mat[13];
                        nodes[i].t[2] = mat[14];
                        float sx = sqrtf(mat[0] * mat[0] + mat[1] * mat[1] + mat[2] * mat[2]);
                        float sy = sqrtf(mat[4] * mat[4] + mat[5] * mat[5] + mat[6] * mat[6]);
                        float sz = sqrtf(mat[8] * mat[8] + mat[9] * mat[9] + mat[10] * mat[10]);
                        float det = mat[0] * (mat[5] * mat[10] - mat[6] * mat[9])
                                  - mat[4] * (mat[1] * mat[10] - mat[2] * mat[9])
                                  + mat[8] * (mat[1] * mat[6]  - mat[2] * mat[5]);
                        if (det < 0.0f) {
                            sx = -sx;
                        }
                        nodes[i].s[0] = sx;
                        nodes[i].s[1] = sy;
                        nodes[i].s[2] = sz;
                        if (fabsf(sx) > 1e-6f && fabsf(sy) > 1e-6f && fabsf(sz) > 1e-6f) {
                            float m00 = mat[0] / sx, m10 = mat[1] / sx, m20 = mat[2] / sx;
                            float m01 = mat[4] / sy, m11 = mat[5] / sy, m21 = mat[6] / sy;
                            float m02 = mat[8] / sz, m12 = mat[9] / sz, m22 = mat[10] / sz;
                            float trace = m00 + m11 + m22;
                            if (trace > 0.0f) {
                                float s = 0.5f / sqrtf(trace + 1.0f);
                                nodes[i].r[3] = 0.25f / s;
                                nodes[i].r[0] = (m21 - m12) * s;
                                nodes[i].r[1] = (m02 - m20) * s;
                                nodes[i].r[2] = (m10 - m01) * s;
                            } else if (m00 > m11 && m00 > m22) {
                                float s = 2.0f * sqrtf(max(1.0f + m00 - m11 - m22, 1e-12f));
                                nodes[i].r[3] = (m21 - m12) / s;
                                nodes[i].r[0] = 0.25f * s;
                                nodes[i].r[1] = (m01 + m10) / s;
                                nodes[i].r[2] = (m02 + m20) / s;
                            } else if (m11 > m22) {
                                float s = 2.0f * sqrtf(max(1.0f + m11 - m00 - m22, 1e-12f));
                                nodes[i].r[3] = (m02 - m20) / s;
                                nodes[i].r[0] = (m01 + m10) / s;
                                nodes[i].r[1] = 0.25f * s;
                                nodes[i].r[2] = (m12 + m21) / s;
                            } else {
                                float s = 2.0f * sqrtf(max(1.0f + m22 - m00 - m11, 1e-12f));
                                nodes[i].r[3] = (m10 - m01) / s;
                                nodes[i].r[0] = (m02 + m20) / s;
                                nodes[i].r[1] = (m12 + m21) / s;
                                nodes[i].r[2] = 0.25f * s;
                            }
                        }
                    }
                }
                if (r_j_find_key(s0, s1, "translation", &f)) r_j_parse_float_array(f, nodes[i].t, 3);
                if (r_j_find_key(s0, s1, "rotation", &f))    r_j_parse_float_array(f, nodes[i].r, 4);
                if (r_j_find_key(s0, s1, "scale", &f))       r_j_parse_float_array(f, nodes[i].s, 3);
                {
                    float qlen2 = nodes[i].r[0] * nodes[i].r[0] + nodes[i].r[1] * nodes[i].r[1] +
                                  nodes[i].r[2] * nodes[i].r[2] + nodes[i].r[3] * nodes[i].r[3];
                    if (isfinite(qlen2) && qlen2 > 1e-12f) {
                        float inv_ql = 1.0f / sqrtf(qlen2);
                        nodes[i].r[0] *= inv_ql;
                        nodes[i].r[1] *= inv_ql;
                        nodes[i].r[2] *= inv_ql;
                        nodes[i].r[3] *= inv_ql;
                    } else {
                        Vector4Set(nodes[i].r, 0.0f, 0.0f, 0.0f, 1.0f);
                    }
                }
                if (r_j_find_key(s0, s1, "children", &f)) {
                    r_jslice_t ch[64];
                    int nc = r_j_iter_array(f, ch, 64);
                    for (int c = 0; c < nc; ++c) {
                        int ci = -1;
                        if (r_j_slice_to_int(ch[c], &ci) && ci >= 0 && ci < num_nodes &&
                            nodes[i].num_children < 64) {
                            nodes[i].children[nodes[i].num_children++] = ci;
                        }
                    }
                }
            }
            for (int i = 0; i < num_nodes; ++i) {
                for (int c = 0; c < nodes[i].num_children; ++c) {
                    nodes[nodes[i].children[c]].parent = i;
                }
            }
            /* Preserve full scene node hierarchy (+ EXT_mesh_gpu_instancing) */
            out_model->scene_nodes = (r_gltf_scene_node_t *)calloc((size_t)num_nodes, sizeof(r_gltf_scene_node_t));
            if (!out_model->scene_nodes) goto cleanup;
            out_model->num_scene_nodes = (uint32_t)num_nodes;
            for (int i = 0; i < num_nodes; ++i) {
                r_gltf_scene_node_t *sn = &out_model->scene_nodes[i];
                Q_strlcpy(sn->name, nodes[i].name, sizeof(sn->name));
                sn->parent = nodes[i].parent;
                sn->mesh_index = nodes[i].mesh_index;
                sn->camera_index = nodes[i].camera_index;
                sn->light_index = nodes[i].light_index;
                VectorCopy(nodes[i].t, sn->translation);
                Vector4Copy(nodes[i].r, sn->rotation);
                VectorCopy(nodes[i].s, sn->scale);

                if (nodes[i].inst_attrs.start) {
                    const char *ia0 = nodes[i].inst_attrs.start;
                    const char *ia1 = ia0 + nodes[i].inst_attrs.len;
                    int t_acc = -1, r_acc = -1, s_acc = -1;
                    r_jslice_t af;
                    if (r_j_find_key(ia0, ia1, "TRANSLATION", &af)) r_j_slice_to_int(af, &t_acc);
                    if (r_j_find_key(ia0, ia1, "ROTATION", &af))    r_j_slice_to_int(af, &r_acc);
                    if (r_j_find_key(ia0, ia1, "SCALE", &af))       r_j_slice_to_int(af, &s_acc);
                    uint32_t inst_cnt = 0;
                    if (t_acc >= 0 && t_acc < num_accs && accs[t_acc].component_type == 5126 && accs[t_acc].num_comps == 3)
                        inst_cnt = accs[t_acc].count;
                    else if (r_acc >= 0 && r_acc < num_accs && accs[r_acc].component_type == 5126 && accs[r_acc].num_comps == 4)
                        inst_cnt = accs[r_acc].count;
                    else if (s_acc >= 0 && s_acc < num_accs && accs[s_acc].component_type == 5126 && accs[s_acc].num_comps == 3)
                        inst_cnt = accs[s_acc].count;

                    if (inst_cnt > 0 && inst_cnt <= R_GLTF_MAX_INSTANCES) {
                        const byte *tp = NULL, *rp = NULL, *sp = NULL;
                        size_t ts = 0, rs = 0, ss = 0;
                        bool inst_ok = true;
                        if (t_acc >= 0) {
                            if (t_acc >= num_accs || accs[t_acc].count != inst_cnt ||
                                accs[t_acc].component_type != 5126 || accs[t_acc].num_comps != 3 ||
                                !r_gltf_accessor_ptr(&accs[t_acc], views, num_views, bufs, num_bufs, &tp, &ts))
                                inst_ok = false;
                        }
                        if (r_acc >= 0 && inst_ok) {
                            if (r_acc >= num_accs || accs[r_acc].count != inst_cnt ||
                                accs[r_acc].component_type != 5126 || accs[r_acc].num_comps != 4 ||
                                !r_gltf_accessor_ptr(&accs[r_acc], views, num_views, bufs, num_bufs, &rp, &rs))
                                inst_ok = false;
                        }
                        if (s_acc >= 0 && inst_ok) {
                            if (s_acc >= num_accs || accs[s_acc].count != inst_cnt ||
                                accs[s_acc].component_type != 5126 || accs[s_acc].num_comps != 3 ||
                                !r_gltf_accessor_ptr(&accs[s_acc], views, num_views, bufs, num_bufs, &sp, &ss))
                                inst_ok = false;
                        }
                        if (inst_ok) {
                            sn->instances = (r_gltf_instance_t *)calloc(inst_cnt, sizeof(r_gltf_instance_t));
                            if (!sn->instances) goto cleanup;
                            for (uint32_t k = 0; k < inst_cnt; ++k) {
                                r_gltf_instance_t *ins = &sn->instances[k];
                                VectorSet(ins->translation, 0.0f, 0.0f, 0.0f);
                                Vector4Set(ins->rotation, 0.0f, 0.0f, 0.0f, 1.0f);
                                VectorSet(ins->scale, 1.0f, 1.0f, 1.0f);
                                if (tp) {
                                    const byte *p = tp + (size_t)k * ts;
                                    float x = r_gltf_read_f32_le(p + 0), y = r_gltf_read_f32_le(p + 4), z = r_gltf_read_f32_le(p + 8);
                                    if (!isfinite(x) || !isfinite(y) || !isfinite(z)) { inst_ok = false; break; }
                                    VectorSet(ins->translation, x, y, z);
                                }
                                if (rp) {
                                    const byte *p = rp + (size_t)k * rs;
                                    float x = r_gltf_read_f32_le(p + 0), y = r_gltf_read_f32_le(p + 4),
                                          z = r_gltf_read_f32_le(p + 8), w = r_gltf_read_f32_le(p + 12);
                                    if (!isfinite(x) || !isfinite(y) || !isfinite(z) || !isfinite(w)) { inst_ok = false; break; }
                                    float ql = sqrtf(x * x + y * y + z * z + w * w);
                                    if (ql > 1e-6f) Vector4Set(ins->rotation, x / ql, y / ql, z / ql, w / ql);
                                }
                                if (sp) {
                                    const byte *p = sp + (size_t)k * ss;
                                    float x = r_gltf_read_f32_le(p + 0), y = r_gltf_read_f32_le(p + 4), z = r_gltf_read_f32_le(p + 8);
                                    if (!isfinite(x) || !isfinite(y) || !isfinite(z)) { inst_ok = false; break; }
                                    VectorSet(ins->scale, x, y, z);
                                }
                            }
                            if (inst_ok) {
                                sn->num_instances = inst_cnt;
                            } else {
                                free(sn->instances);
                                sn->instances = NULL;
                            }
                        }
                    }
                }
            }
        }
    }

    int node_to_joint[R_GLTF_MAX_NODES];
    for (int i = 0; i < R_GLTF_MAX_NODES; ++i) node_to_joint[i] = -1;

    if (root.skins.start) {
        r_jslice_t skins_arr[4];
        int nskins = r_j_iter_array(root.skins, skins_arr, 4);
        if (nskins > 0) {
            const char *s0 = skins_arr[0].start, *s1 = s0 + skins_arr[0].len;
            r_jslice_t j_sl, ibm_sl;
            if (r_j_find_key(s0, s1, "joints", &j_sl)) {
                int nj = r_j_iter_array(j_sl, tmp_arr, (int)R_GLTF_MAX_JOINTS);
                if (nj > 0 && nj <= (int)R_GLTF_MAX_JOINTS) {
                    out_model->joints = (r_gltf_joint_t *)calloc((size_t)nj, sizeof(r_gltf_joint_t));
                    if (!out_model->joints) goto cleanup;
                    out_model->num_joints = (uint32_t)nj;
                    int joint_nodes[R_GLTF_MAX_JOINTS];
                    for (int j = 0; j < nj; ++j) {
                        int ni = -1;
                        if (!r_j_slice_to_int(tmp_arr[j], &ni) || ni < 0 || ni >= num_nodes) {
                            goto cleanup;
                        }
                        joint_nodes[j] = ni;
                        node_to_joint[ni] = j;
                        r_gltf_joint_t *jt = &out_model->joints[j];
                        Q_strlcpy(jt->name, nodes[ni].name, sizeof(jt->name));
                        VectorCopy(nodes[ni].t, jt->translation);
                        Vector4Copy(nodes[ni].r, jt->rotation);
                        VectorCopy(nodes[ni].s, jt->scale);
                        jt->inv_bind_mat[0] = jt->inv_bind_mat[5] =
                        jt->inv_bind_mat[10] = jt->inv_bind_mat[15] = 1.0f;
                    }
                    for (int j = 0; j < nj; ++j) {
                        int pnode = nodes[joint_nodes[j]].parent;
                        out_model->joints[j].parent = (pnode >= 0) ? node_to_joint[pnode] : -1;
                    }
                    int ibm_acc = -1;
                    if (r_j_find_key(s0, s1, "inverseBindMatrices", &ibm_sl) &&
                        r_j_slice_to_int(ibm_sl, &ibm_acc) &&
                        ibm_acc >= 0 && ibm_acc < num_accs &&
                        accs[ibm_acc].component_type == 5126 && accs[ibm_acc].num_comps == 16 &&
                        accs[ibm_acc].count >= (uint32_t)nj) {
                        const byte *ptr = NULL;
                        size_t stride = 0;
                        if (r_gltf_accessor_ptr(&accs[ibm_acc], views, num_views, bufs, num_bufs, &ptr, &stride)) {
                            for (int j = 0; j < nj; ++j) {
                                const byte *mp = ptr + (size_t)j * stride;
                                for (int k = 0; k < 16; ++k) {
                                    float mv = r_gltf_read_f32_le(mp + k * 4);
                                    if (!isfinite(mv)) {
                                        goto cleanup;
                                    }
                                    out_model->joints[j].inv_bind_mat[k] = mv;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    /* 7. Meshes & Primitives */
    if (!root.meshes.start) {
        goto cleanup;
    }
    meshes_arr = (r_jslice_t *)malloc(R_GLTF_MAX_MESHES * sizeof(r_jslice_t));
    prims_arr = (r_jslice_t *)malloc(R_GLTF_MAX_PRIMS * sizeof(r_jslice_t));
    if (!meshes_arr || !prims_arr) {
        goto cleanup;
    }
    int num_meshes = r_j_iter_array(root.meshes, meshes_arr, (int)R_GLTF_MAX_MESHES);
    if (num_meshes <= 0) {
        goto cleanup;
    }
    out_model->num_meshes = (uint32_t)num_meshes;

    out_model->primitives = (r_gltf_primitive_t *)calloc(R_GLTF_MAX_PRIMS, sizeof(r_gltf_primitive_t));
    if (!out_model->primitives) {
        goto cleanup;
    }

    bool have_bounds = false;
    for (int mi = 0; mi < num_meshes && out_model->num_primitives < R_GLTF_MAX_PRIMS; ++mi) {
        r_jslice_t prims_sl;
        if (!r_j_find_key(meshes_arr[mi].start, meshes_arr[mi].start + meshes_arr[mi].len,
                          "primitives", &prims_sl)) {
            continue;
        }
        int np = r_j_iter_array(prims_sl, prims_arr, (int)R_GLTF_MAX_PRIMS);
        if (np < 0) {
            goto cleanup;
        }

        for (int pi = 0; pi < np && out_model->num_primitives < R_GLTF_MAX_PRIMS; ++pi) {
            const char *p0 = prims_arr[pi].start, *p1 = p0 + prims_arr[pi].len;
            r_jslice_t attr_sl, idx_sl, mat_sl, f;
            int prim_mode = 4; /* glTF default TRIANGLES */
            if (r_j_find_key(p0, p1, "mode", &f)) {
                if (!r_j_slice_to_int(f, &prim_mode) || prim_mode != 4) {
                    goto cleanup;
                }
            }
            if (!r_j_find_key(p0, p1, "attributes", &attr_sl)) {
                goto cleanup;
            }
            const char *a0 = attr_sl.start, *a1 = a0 + attr_sl.len;
            int pos_acc = -1, norm_acc = -1, uv_acc = -1, tan_acc = -1, j_acc = -1, w_acc = -1;
            if (!r_j_find_key(a0, a1, "POSITION", &f) || !r_j_slice_to_int(f, &pos_acc) ||
                pos_acc < 0 || pos_acc >= num_accs ||
                accs[pos_acc].component_type != 5126 || accs[pos_acc].num_comps != 3) {
                goto cleanup;
            }
            if (r_j_find_key(a0, a1, "NORMAL", &f))     r_j_slice_to_int(f, &norm_acc);
            if (r_j_find_key(a0, a1, "TEXCOORD_0", &f)) r_j_slice_to_int(f, &uv_acc);
            if (r_j_find_key(a0, a1, "TANGENT", &f))    r_j_slice_to_int(f, &tan_acc);
            if (r_j_find_key(a0, a1, "JOINTS_0", &f))   r_j_slice_to_int(f, &j_acc);
            if (r_j_find_key(a0, a1, "WEIGHTS_0", &f))  r_j_slice_to_int(f, &w_acc);

            uint32_t nv = accs[pos_acc].count;
            if (nv == 0 || nv > R_GLTF_MAX_VERTICES) {
                goto cleanup;
            }

            const byte *pos_p = NULL, *norm_p = NULL, *uv_p = NULL, *tan_p = NULL, *j_p = NULL, *w_p = NULL;
            size_t pos_s = 0, norm_s = 0, uv_s = 0, tan_s = 0, j_s = 0, w_s = 0;
            if (!r_gltf_accessor_ptr(&accs[pos_acc], views, num_views, bufs, num_bufs, &pos_p, &pos_s)) {
                goto cleanup;
            }
            if (norm_acc >= 0 && norm_acc < num_accs && accs[norm_acc].count == nv &&
                accs[norm_acc].component_type == 5126 && accs[norm_acc].num_comps == 3) {
                if (!r_gltf_accessor_ptr(&accs[norm_acc], views, num_views, bufs, num_bufs, &norm_p, &norm_s))
                    goto cleanup;
            }
            if (uv_acc >= 0 && uv_acc < num_accs && accs[uv_acc].count == nv &&
                accs[uv_acc].component_type == 5126 && accs[uv_acc].num_comps == 2) {
                if (!r_gltf_accessor_ptr(&accs[uv_acc], views, num_views, bufs, num_bufs, &uv_p, &uv_s))
                    goto cleanup;
            }
            if (tan_acc >= 0 && tan_acc < num_accs && accs[tan_acc].count == nv &&
                accs[tan_acc].component_type == 5126 && accs[tan_acc].num_comps == 4) {
                if (!r_gltf_accessor_ptr(&accs[tan_acc], views, num_views, bufs, num_bufs, &tan_p, &tan_s))
                    goto cleanup;
            }
            bool skinned = false;
            if (out_model->num_joints > 0 &&
                j_acc >= 0 && j_acc < num_accs && w_acc >= 0 && w_acc < num_accs &&
                accs[j_acc].count == nv && accs[w_acc].count == nv &&
                accs[j_acc].num_comps == 4 && accs[w_acc].num_comps == 4 &&
                (accs[j_acc].component_type == 5121 || accs[j_acc].component_type == 5123) &&
                (accs[w_acc].component_type == 5126 || accs[w_acc].component_type == 5121 ||
                 accs[w_acc].component_type == 5123)) {
                if (!r_gltf_accessor_ptr(&accs[j_acc], views, num_views, bufs, num_bufs, &j_p, &j_s) ||
                    !r_gltf_accessor_ptr(&accs[w_acc], views, num_views, bufs, num_bufs, &w_p, &w_s)) {
                    goto cleanup;
                }
                skinned = true;
            }

            r_gltf_primitive_t *prim = &out_model->primitives[out_model->num_primitives++];
            prim->mesh_index = mi;
            prim->material_index = -1;
            if (r_j_find_key(p0, p1, "material", &mat_sl)) {
                int midx = -1;
                if (r_j_slice_to_int(mat_sl, &midx) && midx >= 0 && midx < (int)out_model->num_materials) {
                    prim->material_index = midx;
                }
            }

            prim->vertices = (r_gltf_vertex_t *)calloc(nv, sizeof(r_gltf_vertex_t));
            if (!prim->vertices) goto cleanup;
            prim->num_vertices = nv;
            prim->has_skinning = skinned;
            prim->has_tangents = (tan_p != NULL);

            for (uint32_t v = 0; v < nv; ++v) {
                r_gltf_vertex_t *dst = &prim->vertices[v];
                const byte *pp = pos_p + (size_t)v * pos_s;
                dst->pos[0] = r_gltf_read_f32_le(pp + 0);
                dst->pos[1] = r_gltf_read_f32_le(pp + 4);
                dst->pos[2] = r_gltf_read_f32_le(pp + 8);
                if (!isfinite(dst->pos[0]) || !isfinite(dst->pos[1]) || !isfinite(dst->pos[2])) {
                    goto cleanup;
                }
                if (!have_bounds) {
                    VectorCopy(dst->pos, out_model->mins);
                    VectorCopy(dst->pos, out_model->maxs);
                    have_bounds = true;
                } else {
                    for (int k = 0; k < 3; ++k) {
                        if (dst->pos[k] < out_model->mins[k]) out_model->mins[k] = dst->pos[k];
                        if (dst->pos[k] > out_model->maxs[k]) out_model->maxs[k] = dst->pos[k];
                    }
                }
                if (norm_p) {
                    const byte *np = norm_p + (size_t)v * norm_s;
                    float nx = r_gltf_read_f32_le(np + 0);
                    float ny = r_gltf_read_f32_le(np + 4);
                    float nz = r_gltf_read_f32_le(np + 8);
                    float nl = (isfinite(nx) && isfinite(ny) && isfinite(nz))
                                   ? sqrtf(nx * nx + ny * ny + nz * nz)
                                   : 0.0f;
                    if (isfinite(nl) && nl > 1e-6f) {
                        VectorSet(dst->normal, nx / nl, ny / nl, nz / nl);
                    } else {
                        VectorSet(dst->normal, 0.0f, 0.0f, 1.0f);
                    }
                } else {
                    VectorSet(dst->normal, 0.0f, 0.0f, 1.0f);
                }
                if (uv_p) {
                    const byte *up = uv_p + (size_t)v * uv_s;
                    float u = r_gltf_read_f32_le(up + 0);
                    float vv = r_gltf_read_f32_le(up + 4);
                    dst->uv[0] = isfinite(u) ? u : 0.0f;
                    dst->uv[1] = isfinite(vv) ? vv : 0.0f;
                }
                if (tan_p) {
                    const byte *tp = tan_p + (size_t)v * tan_s;
                    float tx = r_gltf_read_f32_le(tp + 0);
                    float ty = r_gltf_read_f32_le(tp + 4);
                    float tz = r_gltf_read_f32_le(tp + 8);
                    float tw = r_gltf_read_f32_le(tp + 12);
                    float tl = (isfinite(tx) && isfinite(ty) && isfinite(tz))
                                   ? sqrtf(tx * tx + ty * ty + tz * tz)
                                   : 0.0f;
                    if (isfinite(tl) && tl > 1e-6f && isfinite(tw)) {
                        Vector4Set(dst->tangent, tx / tl, ty / tl, tz / tl, (tw < 0.0f) ? -1.0f : 1.0f);
                    } else {
                        Vector4Set(dst->tangent, 1.0f, 0.0f, 0.0f, 1.0f);
                    }
                } else {
                    Vector4Set(dst->tangent, 1.0f, 0.0f, 0.0f, 1.0f);
                }
                if (skinned) {
                    const byte *jp = j_p + (size_t)v * j_s;
                    const byte *wp = w_p + (size_t)v * w_s;
                    float wsum = 0.0f;
                    for (int k = 0; k < 4; ++k) {
                        uint16_t jv = (accs[j_acc].component_type == 5121)
                                          ? (uint16_t)jp[k]
                                          : r_gltf_read_u16_le(jp + k * 2);
                        if (out_model->num_joints > 0 && jv >= out_model->num_joints) {
                            goto cleanup;
                        }
                        dst->joints[k] = jv;
                        float raw_w = 0.0f;
                        if (accs[w_acc].component_type == 5126) {
                            raw_w = r_gltf_read_f32_le(wp + k * 4);
                        } else if (accs[w_acc].component_type == 5121) {
                            raw_w = (float)wp[k] * (1.0f / 255.0f);
                        } else {
                            raw_w = (float)r_gltf_read_u16_le(wp + k * 2) * (1.0f / 65535.0f);
                        }
                        float wv = (isfinite(raw_w) && raw_w > 0.0f) ? raw_w : 0.0f;
                        dst->weights[k] = wv;
                        wsum += wv;
                    }
                    if (isfinite(wsum) && wsum > 1e-6f) {
                        for (int k = 0; k < 4; ++k) dst->weights[k] /= wsum;
                    } else {
                        dst->weights[0] = 1.0f;
                        dst->weights[1] = dst->weights[2] = dst->weights[3] = 0.0f;
                    }
                }
            }

            /* Indices (indexed or sequential triangle list) */
            if (r_j_find_key(p0, p1, "indices", &idx_sl)) {
                int i_acc = -1;
                if (!r_j_slice_to_int(idx_sl, &i_acc) || i_acc < 0 || i_acc >= num_accs ||
                    accs[i_acc].num_comps != 1) {
                    goto cleanup;
                }
                uint32_t ni = accs[i_acc].count;
                if (ni < 3 || (ni % 3u) != 0 || ni > R_GLTF_MAX_INDICES) {
                    goto cleanup;
                }
                const byte *ip = NULL;
                size_t is = 0;
                if (!r_gltf_accessor_ptr(&accs[i_acc], views, num_views, bufs, num_bufs, &ip, &is)) {
                    goto cleanup;
                }
                prim->indices = (uint32_t *)malloc((size_t)ni * sizeof(uint32_t));
                if (!prim->indices) goto cleanup;
                prim->num_indices = ni;
                for (uint32_t k = 0; k < ni; ++k) {
                    const byte *ep = ip + (size_t)k * is;
                    uint32_t idx = 0;
                    if (accs[i_acc].component_type == 5121)      idx = ep[0];
                    else if (accs[i_acc].component_type == 5123) idx = r_gltf_read_u16_le(ep);
                    else if (accs[i_acc].component_type == 5125) idx = r_gltf_read_u32_le(ep);
                    else goto cleanup;
                    if (idx >= nv) {
                        goto cleanup;
                    }
                    prim->indices[k] = idx;
                }
            } else {
                if (nv < 3 || (nv % 3u) != 0) {
                    goto cleanup;
                }
                prim->indices = (uint32_t *)malloc((size_t)nv * sizeof(uint32_t));
                if (!prim->indices) goto cleanup;
                prim->num_indices = nv;
                for (uint32_t k = 0; k < nv; ++k) {
                    prim->indices[k] = k;
                }
            }

            /* Generate smooth normals & tangents when omitted by asset */
            if (!norm_p) {
                for (uint32_t v = 0; v < nv; ++v) VectorClear(prim->vertices[v].normal);
                for (uint32_t k = 0; k < prim->num_indices; k += 3) {
                    uint32_t i0 = prim->indices[k], i1 = prim->indices[k + 1], i2 = prim->indices[k + 2];
                    vec3_t e1, e2, fn;
                    VectorSubtract(prim->vertices[i1].pos, prim->vertices[i0].pos, e1);
                    VectorSubtract(prim->vertices[i2].pos, prim->vertices[i0].pos, e2);
                    CrossProduct(e1, e2, fn);
                    VectorAdd(prim->vertices[i0].normal, fn, prim->vertices[i0].normal);
                    VectorAdd(prim->vertices[i1].normal, fn, prim->vertices[i1].normal);
                    VectorAdd(prim->vertices[i2].normal, fn, prim->vertices[i2].normal);
                }
                for (uint32_t v = 0; v < nv; ++v) {
                    if (VectorLength(prim->vertices[v].normal) > 1e-6f) {
                        VectorNormalize(prim->vertices[v].normal);
                    } else {
                        VectorSet(prim->vertices[v].normal, 0.0f, 0.0f, 1.0f);
                    }
                }
            }
            if (!tan_p) {
                vec4_t *tans = (vec4_t *)malloc((size_t)nv * sizeof(vec4_t));
                if (tans) {
                    const size_t vstride = sizeof(r_gltf_vertex_t) / sizeof(float);
                    R_Tangent_ComputeMesh(&prim->vertices[0].pos[0], vstride,
                                          &prim->vertices[0].normal[0], vstride,
                                          &prim->vertices[0].uv[0], vstride,
                                          nv, prim->indices, prim->num_indices, tans);
                    for (uint32_t v = 0; v < nv; ++v) {
                        Vector4Copy(tans[v], prim->vertices[v].tangent);
                    }
                    free(tans);
                    prim->has_tangents = true;
                }
            }
        }
    }

    if (out_model->num_primitives == 0) {
        goto cleanup;
    }

    /* 8. Animations (skeletal joints AND rigid/hierarchical scene nodes) */
    if ((out_model->num_joints > 0 || out_model->num_scene_nodes > 0) && root.animations.start) {
        r_jslice_t anims_arr[R_GLTF_MAX_ANIMS];
        int nanims = r_j_iter_array(root.animations, anims_arr, (int)R_GLTF_MAX_ANIMS);
        if (nanims > 0) {
            out_model->animations = (r_gltf_animation_t *)calloc((size_t)nanims, sizeof(r_gltf_animation_t));
            if (!out_model->animations) {
                goto cleanup;
            }
            out_model->num_animations = (uint32_t)nanims;

            enum { R_GLTF_MAX_ANIM_ENTRIES = 768 };
            typedef struct { int input; int output; uint8_t interp; } r_gltf_sampler_t;
            r_jslice_t *samp_arr = (r_jslice_t *)malloc(R_GLTF_MAX_ANIM_ENTRIES * sizeof(*samp_arr));
            r_gltf_sampler_t *samps = (r_gltf_sampler_t *)malloc(R_GLTF_MAX_ANIM_ENTRIES * sizeof(*samps));
            r_jslice_t *ch_arr = (r_jslice_t *)malloc(R_GLTF_MAX_ANIM_ENTRIES * sizeof(*ch_arr));
            if (!samp_arr || !samps || !ch_arr) {
                free(samp_arr);
                free(samps);
                free(ch_arr);
                goto cleanup;
            }
            for (int ai = 0; ai < nanims; ++ai) {
                r_gltf_animation_t *anim = &out_model->animations[ai];
                const char *a0 = anims_arr[ai].start, *a1 = a0 + anims_arr[ai].len;
                r_jslice_t f, samp_sl, ch_sl;
                if (r_j_find_key(a0, a1, "name", &f)) {
                    r_j_slice_to_string(f, anim->name, sizeof(anim->name));
                }
                if (!r_j_find_key(a0, a1, "samplers", &samp_sl) ||
                    !r_j_find_key(a0, a1, "channels", &ch_sl)) {
                    continue;
                }
                int nsamps = r_j_iter_array(samp_sl, samp_arr, R_GLTF_MAX_ANIM_ENTRIES);
                if (nsamps <= 0) {
                    continue;
                }
                for (int si = 0; si < nsamps; ++si) {
                    samps[si].input = -1;
                    samps[si].output = -1;
                    samps[si].interp = R_GLTF_INTERP_LINEAR;
                    const char *s0 = samp_arr[si].start, *s1 = s0 + samp_arr[si].len;
                    r_jslice_t sf;
                    if (r_j_find_key(s0, s1, "input", &sf))  r_j_slice_to_int(sf, &samps[si].input);
                    if (r_j_find_key(s0, s1, "output", &sf)) r_j_slice_to_int(sf, &samps[si].output);
                    if (r_j_find_key(s0, s1, "interpolation", &sf)) {
                        char istr[24] = { 0 };
                        if (r_j_slice_to_string(sf, istr, sizeof(istr))) {
                            if (!Q_stricmp(istr, "STEP")) {
                                samps[si].interp = R_GLTF_INTERP_STEP;
                            } else if (!Q_stricmp(istr, "CUBICSPLINE")) {
                                samps[si].interp = R_GLTF_INTERP_CUBICSPLINE;
                            }
                        }
                    }
                }

                int nchs = r_j_iter_array(ch_sl, ch_arr, R_GLTF_MAX_ANIM_ENTRIES);
                if (nchs <= 0) {
                    continue;
                }
                anim->channels = (r_gltf_anim_channel_t *)calloc((size_t)nchs, sizeof(r_gltf_anim_channel_t));
                if (!anim->channels) {
                    free(samp_arr);
                    free(samps);
                    free(ch_arr);
                    goto cleanup;
                }
                for (int ci = 0; ci < nchs; ++ci) {
                    const char *c0 = ch_arr[ci].start, *c1 = c0 + ch_arr[ci].len;
                    r_jslice_t sf, tgt_sl;
                    int samp_idx = -1, tgt_node = -1;
                    char path_str[32] = { 0 };
                    if (!r_j_find_key(c0, c1, "sampler", &sf) || !r_j_slice_to_int(sf, &samp_idx) ||
                        samp_idx < 0 || samp_idx >= nsamps) {
                        continue;
                    }
                    if (!r_j_find_key(c0, c1, "target", &tgt_sl)) {
                        continue;
                    }
                    const char *t0 = tgt_sl.start, *t1 = t0 + tgt_sl.len;
                    if (!r_j_find_key(t0, t1, "node", &sf) || !r_j_slice_to_int(sf, &tgt_node) ||
                        tgt_node < 0 || tgt_node >= num_nodes) {
                        continue;
                    }
                    if (!r_j_find_key(t0, t1, "path", &sf) ||
                        !r_j_slice_to_string(sf, path_str, sizeof(path_str))) {
                        continue;
                    }
                    const bool is_t = !Q_stricmp(path_str, "translation");
                    const bool is_r = !Q_stricmp(path_str, "rotation");
                    const bool is_s = !Q_stricmp(path_str, "scale");
                    if (!is_t && !is_r && !is_s) {
                        continue;
                    }
                    const int in_acc = samps[samp_idx].input;
                    const int out_acc = samps[samp_idx].output;
                    const uint8_t interp = samps[samp_idx].interp;
                    const bool is_cubic = (interp == R_GLTF_INTERP_CUBICSPLINE);
                    const uint32_t want_comps = is_r ? 4u : 3u;
                    const uint32_t out_mult = is_cubic ? 3u : 1u;
                    if (in_acc < 0 || in_acc >= num_accs || out_acc < 0 || out_acc >= num_accs ||
                        accs[in_acc].component_type != 5126 || accs[in_acc].num_comps != 1u ||
                        accs[out_acc].component_type != 5126 || accs[out_acc].num_comps != want_comps ||
                        accs[in_acc].count == 0u || accs[in_acc].count > 4096u ||
                        accs[out_acc].count < accs[in_acc].count * out_mult) {
                        continue;
                    }
                    const byte *in_p = NULL, *out_p = NULL;
                    size_t in_s = 0, out_s = 0;
                    if (!r_gltf_accessor_ptr(&accs[in_acc], views, num_views, bufs, num_bufs, &in_p, &in_s) ||
                        !r_gltf_accessor_ptr(&accs[out_acc], views, num_views, bufs, num_bufs, &out_p, &out_s)) {
                        continue;
                    }

                    const uint32_t kc = accs[in_acc].count;
                    r_gltf_anim_channel_t *ch = &anim->channels[anim->num_channels];
                    ch->joint_index = node_to_joint[tgt_node];
                    ch->node_index = tgt_node;
                    ch->key_count = kc;
                    ch->interpolation = interp;
                    ch->times = (float *)malloc((size_t)kc * sizeof(float));
                    if (is_t) {
                        ch->translations = (vec3_t *)malloc((size_t)kc * sizeof(vec3_t));
                        if (is_cubic) {
                            ch->translations_in  = (vec3_t *)malloc((size_t)kc * sizeof(vec3_t));
                            ch->translations_out = (vec3_t *)malloc((size_t)kc * sizeof(vec3_t));
                        }
                    } else if (is_r) {
                        ch->rotations = (vec4_t *)malloc((size_t)kc * sizeof(vec4_t));
                        if (is_cubic) {
                            ch->rotations_in  = (vec4_t *)malloc((size_t)kc * sizeof(vec4_t));
                            ch->rotations_out = (vec4_t *)malloc((size_t)kc * sizeof(vec4_t));
                        }
                    } else {
                        ch->scales = (vec3_t *)malloc((size_t)kc * sizeof(vec3_t));
                        if (is_cubic) {
                            ch->scales_in  = (vec3_t *)malloc((size_t)kc * sizeof(vec3_t));
                            ch->scales_out = (vec3_t *)malloc((size_t)kc * sizeof(vec3_t));
                        }
                    }
                    const bool alloc_ok = ch->times &&
                        (!is_t || (ch->translations && (!is_cubic || (ch->translations_in && ch->translations_out)))) &&
                        (!is_r || (ch->rotations    && (!is_cubic || (ch->rotations_in    && ch->rotations_out)))) &&
                        (!is_s || (ch->scales       && (!is_cubic || (ch->scales_in       && ch->scales_out))));
                    if (!alloc_ok) {
                        free(ch->times);            ch->times = NULL;
                        free(ch->translations);     ch->translations = NULL;
                        free(ch->translations_in);  ch->translations_in = NULL;
                        free(ch->translations_out); ch->translations_out = NULL;
                        free(ch->rotations);        ch->rotations = NULL;
                        free(ch->rotations_in);     ch->rotations_in = NULL;
                        free(ch->rotations_out);    ch->rotations_out = NULL;
                        free(ch->scales);           ch->scales = NULL;
                        free(ch->scales_in);        ch->scales_in = NULL;
                        free(ch->scales_out);       ch->scales_out = NULL;
                        free(samp_arr);
                        free(samps);
                        free(ch_arr);
                        goto cleanup;
                    }

                    bool ch_valid = true;
                    float ch_max_t = 0.0f;
                    for (uint32_t k = 0; k < kc; ++k) {
                        float kt = r_gltf_read_f32_le(in_p + (size_t)k * in_s);
                        if (!isfinite(kt) || kt < 0.0f || (k > 0 && kt < ch->times[k - 1u])) {
                            ch_valid = false;
                            break;
                        }
                        ch->times[k] = kt;
                        if (kt > ch_max_t) {
                            ch_max_t = kt;
                        }
                        const size_t val_idx = is_cubic ? ((size_t)k * 3u + 1u) : (size_t)k;
                        const byte *op = out_p + val_idx * out_s;
                        const byte *op_in  = is_cubic ? (out_p + ((size_t)k * 3u + 0u) * out_s) : NULL;
                        const byte *op_out = is_cubic ? (out_p + ((size_t)k * 3u + 2u) * out_s) : NULL;
                        if (is_t) {
                            float x = r_gltf_read_f32_le(op + 0);
                            float y = r_gltf_read_f32_le(op + 4);
                            float z = r_gltf_read_f32_le(op + 8);
                            if (!isfinite(x) || !isfinite(y) || !isfinite(z)) { ch_valid = false; break; }
                            VectorSet(ch->translations[k], x, y, z);
                            if (is_cubic) {
                                float ix = r_gltf_read_f32_le(op_in + 0), iy = r_gltf_read_f32_le(op_in + 4), iz = r_gltf_read_f32_le(op_in + 8);
                                float ox = r_gltf_read_f32_le(op_out + 0), oy = r_gltf_read_f32_le(op_out + 4), oz = r_gltf_read_f32_le(op_out + 8);
                                if (!isfinite(ix) || !isfinite(iy) || !isfinite(iz) ||
                                    !isfinite(ox) || !isfinite(oy) || !isfinite(oz)) { ch_valid = false; break; }
                                VectorSet(ch->translations_in[k], ix, iy, iz);
                                VectorSet(ch->translations_out[k], ox, oy, oz);
                            }
                        } else if (is_r) {
                            float x = r_gltf_read_f32_le(op + 0);
                            float y = r_gltf_read_f32_le(op + 4);
                            float z = r_gltf_read_f32_le(op + 8);
                            float w = r_gltf_read_f32_le(op + 12);
                            if (!isfinite(x) || !isfinite(y) || !isfinite(z) || !isfinite(w)) { ch_valid = false; break; }
                            float ql = sqrtf(x * x + y * y + z * z + w * w);
                            if (ql > 1e-6f) {
                                Vector4Set(ch->rotations[k], x / ql, y / ql, z / ql, w / ql);
                            } else {
                                Vector4Set(ch->rotations[k], 0.0f, 0.0f, 0.0f, 1.0f);
                            }
                            if (is_cubic) {
                                float ix = r_gltf_read_f32_le(op_in + 0), iy = r_gltf_read_f32_le(op_in + 4), iz = r_gltf_read_f32_le(op_in + 8), iw = r_gltf_read_f32_le(op_in + 12);
                                float ox = r_gltf_read_f32_le(op_out + 0), oy = r_gltf_read_f32_le(op_out + 4), oz = r_gltf_read_f32_le(op_out + 8), ow = r_gltf_read_f32_le(op_out + 12);
                                if (!isfinite(ix) || !isfinite(iy) || !isfinite(iz) || !isfinite(iw) ||
                                    !isfinite(ox) || !isfinite(oy) || !isfinite(oz) || !isfinite(ow)) { ch_valid = false; break; }
                                Vector4Set(ch->rotations_in[k], ix, iy, iz, iw);
                                Vector4Set(ch->rotations_out[k], ox, oy, oz, ow);
                            }
                        } else {
                            float x = r_gltf_read_f32_le(op + 0);
                            float y = r_gltf_read_f32_le(op + 4);
                            float z = r_gltf_read_f32_le(op + 8);
                            if (!isfinite(x) || !isfinite(y) || !isfinite(z)) { ch_valid = false; break; }
                            VectorSet(ch->scales[k], x, y, z);
                            if (is_cubic) {
                                float ix = r_gltf_read_f32_le(op_in + 0), iy = r_gltf_read_f32_le(op_in + 4), iz = r_gltf_read_f32_le(op_in + 8);
                                float ox = r_gltf_read_f32_le(op_out + 0), oy = r_gltf_read_f32_le(op_out + 4), oz = r_gltf_read_f32_le(op_out + 8);
                                if (!isfinite(ix) || !isfinite(iy) || !isfinite(iz) ||
                                    !isfinite(ox) || !isfinite(oy) || !isfinite(oz)) { ch_valid = false; break; }
                                VectorSet(ch->scales_in[k], ix, iy, iz);
                                VectorSet(ch->scales_out[k], ox, oy, oz);
                            }
                        }
                    }
                    if (!ch_valid) {
                        free(ch->times);            ch->times = NULL;
                        free(ch->translations);     ch->translations = NULL;
                        free(ch->translations_in);  ch->translations_in = NULL;
                        free(ch->translations_out); ch->translations_out = NULL;
                        free(ch->rotations);        ch->rotations = NULL;
                        free(ch->rotations_in);     ch->rotations_in = NULL;
                        free(ch->rotations_out);    ch->rotations_out = NULL;
                        free(ch->scales);           ch->scales = NULL;
                        free(ch->scales_in);        ch->scales_in = NULL;
                        free(ch->scales_out);       ch->scales_out = NULL;
                        ch->key_count = 0;
                        continue;
                    }
                    if (ch_max_t > anim->duration) {
                        anim->duration = ch_max_t;
                    }
                    anim->num_channels++;
                }
            }
            free(samp_arr);
            free(samps);
            free(ch_arr);
        }
    }

    out_model->radius = RadiusFromBounds(out_model->mins, out_model->maxs);
    ok = true;

cleanup:
    for (int i = 0; i < num_bufs; ++i) {
        free(bufs[i].owned_data);
    }
    free(bufs);
    free(views);
    free(accs);
    free(nodes);
    free(tmp_arr);
    free(meshes_arr);
    free(prims_arr);
    free(img_uris);
    free(tex_src);
    if (!ok) {
        R_Gltf_Free(out_model);
    }
    return ok;
}

bool R_Gltf_ResolveUriPath(const char *gltf_path, const char *uri,
                           char *out_path, size_t out_size)
{
    if (!out_path || !out_size) {
        return false;
    }
    out_path[0] = '\0';
    if (!uri || !uri[0]) {
        return false;
    }
    /* Reject data: URIs, URL/drive schemes, and leading root slashes */
    if (!strncmp(uri, "data:", 5) || strchr(uri, ':') != NULL ||
        uri[0] == '/' || uri[0] == '\\') {
        return false;
    }

    char combined[MAX_QPATH * 2];
    combined[0] = '\0';
    if (gltf_path && gltf_path[0]) {
        const char *slash_f = strrchr(gltf_path, '/');
        const char *slash_b = strrchr(gltf_path, '\\');
        const char *slash = (slash_f && slash_b)
            ? (slash_f > slash_b ? slash_f : slash_b)
            : (slash_f ? slash_f : slash_b);
        if (slash) {
            size_t dir_len = (size_t)(slash - gltf_path) + 1u;
            if (dir_len >= sizeof(combined)) {
                return false;
            }
            memcpy(combined, gltf_path, dir_len);
            combined[dir_len] = '\0';
        }
    }
    if (Q_strlcat(combined, uri, sizeof(combined)) >= sizeof(combined)) {
        return false;
    }

    /* Normalize POSIX path segments with strict VFS containment (no .. escaping root) */
    const char *segs[64];
    size_t seg_lens[64];
    int nsegs = 0;
    const char *p = combined;
    while (*p) {
        while (*p == '/' || *p == '\\') {
            p++;
        }
        if (!*p) {
            break;
        }
        const char *start = p;
        while (*p && *p != '/' && *p != '\\') {
            p++;
        }
        size_t slen = (size_t)(p - start);
        if (slen == 1u && start[0] == '.') {
            continue;
        }
        if (slen == 2u && start[0] == '.' && start[1] == '.') {
            if (nsegs <= 0) {
                return false;
            }
            nsegs--;
            continue;
        }
        if (nsegs >= 64) {
            return false;
        }
        segs[nsegs] = start;
        seg_lens[nsegs] = slen;
        nsegs++;
    }
    if (nsegs <= 0) {
        return false;
    }

    size_t pos = 0;
    for (int i = 0; i < nsegs; ++i) {
        if (i > 0) {
            if (pos + 1u >= out_size) {
                out_path[0] = '\0';
                return false;
            }
            out_path[pos++] = '/';
        }
        if (pos + seg_lens[i] >= out_size) {
            out_path[0] = '\0';
            return false;
        }
        memcpy(out_path + pos, segs[i], seg_lens[i]);
        pos += seg_lens[i];
    }
    out_path[pos] = '\0';
    return true;
}

bool R_Gltf_LoadFromVfs(const char *path, r_gltf_model_t *out_model)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!path || !path[0] || !out_model) {
        return false;
    }
    byte *raw = NULL;
    int len = FS_LoadFile(path, (void **)&raw);
    if (len <= 0 || !raw) {
        return false;
    }
    byte *bin_raw = NULL;
    int bin_len = 0;
    const char *pext = COM_FileExtension(path);
    if (pext && *pext == '.') {
        pext++;
    }
    if (pext && !Q_stricmp(pext, "gltf")) {
        char bin_path[MAX_QPATH];
        bin_path[0] = '\0';
        /* Parse buffers[0].uri if specified in the glTF JSON, falling back to <stem>.bin */
        r_jslice_t bufs_sl;
        if (r_j_find_key((const char *)raw, (const char *)raw + len, "buffers", &bufs_sl)) {
            r_jslice_t b0;
            if (r_j_iter_array(bufs_sl, &b0, 1) == 1) {
                r_jslice_t uri_sl;
                char uri_buf[MAX_QPATH] = { 0 };
                if (r_j_find_key(b0.start, b0.start + b0.len, "uri", &uri_sl) &&
                    r_j_slice_to_string(uri_sl, uri_buf, sizeof(uri_buf)) &&
                    uri_buf[0] && strncmp(uri_buf, "data:", 5) != 0) {
                    (void)R_Gltf_ResolveUriPath(path, uri_buf, bin_path, sizeof(bin_path));
                }
            }
        }
        if (!bin_path[0]) {
            COM_StripExtension(bin_path, path, sizeof(bin_path));
            Q_strlcat(bin_path, ".bin", sizeof(bin_path));
        }
        bin_len = FS_LoadFile(bin_path, (void **)&bin_raw);
        if (bin_len < 0) {
            bin_len = 0;
            bin_raw = NULL;
        }
    }
    bool ok = R_Gltf_LoadFromMemory(raw, (size_t)len,
                                    bin_raw, (size_t)bin_len,
                                    path, out_model);
    FS_FreeFile(raw);
    if (bin_raw) {
        FS_FreeFile(bin_raw);
    }
    return ok;
#else
    (void)path;
    (void)out_model;
    return false;
#endif
}

#ifndef FNTECH2_JOBS_TEST_ONLY
static uint64_t r_gltf_vfs_gen;
static bool     r_gltf_vfs_scanned;
static bool     r_gltf_vfs_has_any;

static bool r_gltf_vfs_any_present(void)
{
    uint64_t gen = FS_GetGeneration();
    if (r_gltf_vfs_scanned && r_gltf_vfs_gen == gen) {
        return r_gltf_vfs_has_any;
    }
    r_gltf_vfs_scanned = true;
    r_gltf_vfs_gen = gen;
    r_gltf_vfs_has_any = FS_HasAnyFileWithExt(FS_EXT_BIT_GLB, 0);
    return r_gltf_vfs_has_any;
}
#endif

bool R_Gltf_FindReplacementPath(const char *legacy_model_path,
                                char *out_path, size_t out_size)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!legacy_model_path || !legacy_model_path[0] || !out_path || !out_size) {
        return false;
    }
    if (legacy_model_path[0] == '*') {
        return false;
    }
    if (!r_gltf_vfs_any_present()) {
        return false;
    }
    const char *ext = COM_FileExtension(legacy_model_path);
    if (ext && *ext == '.') {
        ext++;
    }
    if (ext && (!Q_stricmp(ext, "glb") || !Q_stricmp(ext, "gltf"))) {
        if (FS_FileExistsEx(legacy_model_path, FS_TYPE_ANY)) {
            Q_strlcpy(out_path, legacy_model_path, out_size);
            return true;
        }
        return false;
    }
    char stem[MAX_QPATH];
    COM_StripExtension(stem, legacy_model_path, sizeof(stem));
    char cand[MAX_QPATH];
    if (Q_snprintf(cand, sizeof(cand), "%s.glb", stem) < sizeof(cand) &&
        FS_FileExistsEx(cand, FS_TYPE_ANY)) {
        Q_strlcpy(out_path, cand, out_size);
        return true;
    }
    if (Q_snprintf(cand, sizeof(cand), "%s.gltf", stem) < sizeof(cand) &&
        FS_FileExistsEx(cand, FS_TYPE_ANY)) {
        Q_strlcpy(out_path, cand, out_size);
        return true;
    }
    return false;
#else
    (void)legacy_model_path;
    (void)out_path;
    (void)out_size;
    return false;
#endif
}

static void r_gltf_trs_to_mat4(const vec3_t t, const vec4_t r, const vec3_t s, float m[16])
{
    const float x = r[0], y = r[1], z = r[2], w = r[3];
    const float xx = x * x, yy = y * y, zz = z * z;
    const float xy = x * y, xz = x * z, yz = y * z;
    const float wx = w * x, wy = w * y, wz = w * z;

    m[0]  = (1.0f - 2.0f * (yy + zz)) * s[0];
    m[1]  = (2.0f * (xy + wz))        * s[0];
    m[2]  = (2.0f * (xz - wy))        * s[0];
    m[3]  = 0.0f;

    m[4]  = (2.0f * (xy - wz))        * s[1];
    m[5]  = (1.0f - 2.0f * (xx + zz)) * s[1];
    m[6]  = (2.0f * (yz + wx))        * s[1];
    m[7]  = 0.0f;

    m[8]  = (2.0f * (xz + wy))        * s[2];
    m[9]  = (2.0f * (yz - wx))        * s[2];
    m[10] = (1.0f - 2.0f * (xx + yy)) * s[2];
    m[11] = 0.0f;

    m[12] = t[0];
    m[13] = t[1];
    m[14] = t[2];
    m[15] = 1.0f;
}

static void r_gltf_mat4_mul(const float a[16], const float b[16], float out[16])
{
    float r[16];
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            r[col * 4 + row] =
                a[0 * 4 + row] * b[col * 4 + 0] +
                a[1 * 4 + row] * b[col * 4 + 1] +
                a[2 * 4 + row] * b[col * 4 + 2] +
                a[3 * 4 + row] * b[col * 4 + 3];
        }
    }
    memcpy(out, r, sizeof(r));
}

static void r_gltf_quat_slerp(const vec4_t a, const vec4_t b, float t, vec4_t out)
{
    float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    vec4_t b2 = { b[0], b[1], b[2], b[3] };
    if (dot < 0.0f) {
        dot = -dot;
        for (int i = 0; i < 4; ++i) b2[i] = -b2[i];
    }
    if (dot > 0.9995f) {
        for (int i = 0; i < 4; ++i) out[i] = a[i] + t * (b2[i] - a[i]);
    } else {
        float theta0 = acosf(Q_clipf(dot, -1.0f, 1.0f));
        float theta = theta0 * t;
        float s0 = cosf(theta) - dot * sinf(theta) / sinf(theta0);
        float s1 = sinf(theta) / sinf(theta0);
        for (int i = 0; i < 4; ++i) out[i] = a[i] * s0 + b2[i] * s1;
    }
    float len = sqrtf(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
    if (len > 1e-6f) {
        for (int i = 0; i < 4; ++i) out[i] /= len;
    } else {
        Vector4Set(out, 0.0f, 0.0f, 0.0f, 1.0f);
    }
}

void R_Gltf_EvaluatePose(const r_gltf_model_t *model,
                         uint32_t anim_index,
                         float time_sec,
                         float *out_joint_mats)
{
    if (!model || !model->joints || model->num_joints == 0 ||
        model->num_joints > R_GLTF_MAX_JOINTS || !out_joint_mats) {
        return;
    }
    if (!isfinite(time_sec)) {
        time_sec = 0.0f;
    }
    const uint32_t nj = model->num_joints;
    enum { R_GLTF_POSE_STACK_JOINTS = 32 };
    vec3_t   stack_t[R_GLTF_POSE_STACK_JOINTS];
    vec4_t   stack_r[R_GLTF_POSE_STACK_JOINTS];
    vec3_t   stack_s[R_GLTF_POSE_STACK_JOINTS];
    float    stack_world[R_GLTF_POSE_STACK_JOINTS * 16u];
    uint8_t  stack_state[R_GLTF_POSE_STACK_JOINTS];
    uint16_t stack_chain[R_GLTF_POSE_STACK_JOINTS];

    vec3_t   *jt_t = stack_t;
    vec4_t   *jt_r = stack_r;
    vec3_t   *jt_s = stack_s;
    float    *world_mats = stack_world;
    uint8_t  *state = stack_state;
    uint16_t *chain = stack_chain;
    void     *heap_buf = NULL;

    if (nj > R_GLTF_POSE_STACK_JOINTS) {
        size_t sz_t = (size_t)nj * sizeof(vec3_t);
        size_t sz_r = (size_t)nj * sizeof(vec4_t);
        size_t sz_s = (size_t)nj * sizeof(vec3_t);
        size_t sz_w = (size_t)nj * 16u * sizeof(float);
        size_t sz_st = (size_t)nj * sizeof(uint8_t);
        size_t sz_ch = (size_t)nj * sizeof(uint16_t);
        heap_buf = malloc(sz_w + sz_r + sz_t + sz_s + sz_ch + sz_st);
        if (!heap_buf) {
            memset(out_joint_mats, 0, (size_t)nj * 16u * sizeof(float));
            for (uint32_t j = 0; j < nj; ++j) {
                float *m = out_joint_mats + (size_t)j * 16u;
                m[0] = m[5] = m[10] = m[15] = 1.0f;
            }
            return;
        }
        byte *p = (byte *)heap_buf;
        world_mats = (float *)p;       p += sz_w;
        jt_r       = (vec4_t *)p;      p += sz_r;
        jt_t       = (vec3_t *)p;      p += sz_t;
        jt_s       = (vec3_t *)p;      p += sz_s;
        chain      = (uint16_t *)p;    p += sz_ch;
        state      = (uint8_t *)p;
    }

    for (uint32_t j = 0; j < nj; ++j) {
        VectorCopy(model->joints[j].translation, jt_t[j]);
        Vector4Copy(model->joints[j].rotation, jt_r[j]);
        VectorCopy(model->joints[j].scale, jt_s[j]);
    }
    if (anim_index < model->num_animations && model->animations) {
        const r_gltf_animation_t *anim = &model->animations[anim_index];
        float lt = 0.0f;
        if (anim->duration > 1e-4f) {
            if (time_sec <= 0.0f) {
                lt = 0.0f;
            } else if (time_sec <= anim->duration) {
                lt = time_sec;
            } else {
                lt = fmodf(time_sec, anim->duration);
            }
        }
        /* Single O(C) pass over channels with O(log K) binary keyframe search */
        for (uint32_t c = 0; c < anim->num_channels; ++c) {
            const r_gltf_anim_channel_t *ch = &anim->channels[c];
            if (ch->joint_index < 0 || (uint32_t)ch->joint_index >= nj ||
                ch->key_count == 0 || !ch->times) {
                continue;
            }
            const uint32_t j = (uint32_t)ch->joint_index;
            uint32_t k0 = 0, k1 = 0;
            float frac = 0.0f;
            float seg_dt = 0.0f;
            if (ch->key_count == 1u || lt <= ch->times[0]) {
                k0 = k1 = 0;
            } else if (lt >= ch->times[ch->key_count - 1u]) {
                k0 = k1 = ch->key_count - 1u;
            } else {
                /* Binary search for largest k0 with ch->times[k0] <= lt */
                uint32_t lo = 0, hi = ch->key_count - 1u;
                while (lo + 1u < hi) {
                    uint32_t mid = lo + ((hi - lo) >> 1);
                    if (ch->times[mid] <= lt) {
                        lo = mid;
                    } else {
                        hi = mid;
                    }
                }
                k0 = lo;
                k1 = lo + 1u;
                seg_dt = max(ch->times[k1] - ch->times[k0], 1e-5f);
                frac = Q_clipf((lt - ch->times[k0]) / seg_dt, 0.0f, 1.0f);
            }
            if (ch->interpolation == R_GLTF_INTERP_STEP && k0 != k1) {
                frac = 0.0f;
            }
            const bool use_cubic =
                (ch->interpolation == R_GLTF_INTERP_CUBICSPLINE) && (k0 != k1);
            const float s2 = frac * frac;
            const float s3 = s2 * frac;
            const float h00 = 2.0f * s3 - 3.0f * s2 + 1.0f;
            const float h10 = (s3 - 2.0f * s2 + frac) * seg_dt;
            const float h01 = -2.0f * s3 + 3.0f * s2;
            const float h11 = (s3 - s2) * seg_dt;

            if (ch->translations) {
                if (use_cubic && ch->translations_out && ch->translations_in) {
                    for (int a = 0; a < 3; ++a) {
                        jt_t[j][a] = h00 * ch->translations[k0][a] +
                                     h10 * ch->translations_out[k0][a] +
                                     h01 * ch->translations[k1][a] +
                                     h11 * ch->translations_in[k1][a];
                    }
                } else {
                    for (int a = 0; a < 3; ++a)
                        jt_t[j][a] = ch->translations[k0][a] * (1.0f - frac) + ch->translations[k1][a] * frac;
                }
            }
            if (ch->rotations) {
                if (use_cubic && ch->rotations_out && ch->rotations_in) {
                    for (int a = 0; a < 4; ++a) {
                        jt_r[j][a] = h00 * ch->rotations[k0][a] +
                                     h10 * ch->rotations_out[k0][a] +
                                     h01 * ch->rotations[k1][a] +
                                     h11 * ch->rotations_in[k1][a];
                    }
                    float ql = sqrtf(jt_r[j][0] * jt_r[j][0] + jt_r[j][1] * jt_r[j][1] +
                                     jt_r[j][2] * jt_r[j][2] + jt_r[j][3] * jt_r[j][3]);
                    if (isfinite(ql) && ql > 1e-6f) {
                        jt_r[j][0] /= ql; jt_r[j][1] /= ql; jt_r[j][2] /= ql; jt_r[j][3] /= ql;
                    } else {
                        Vector4Set(jt_r[j], 0.0f, 0.0f, 0.0f, 1.0f);
                    }
                } else {
                    r_gltf_quat_slerp(ch->rotations[k0], ch->rotations[k1], frac, jt_r[j]);
                }
            }
            if (ch->scales) {
                if (use_cubic && ch->scales_out && ch->scales_in) {
                    for (int a = 0; a < 3; ++a) {
                        jt_s[j][a] = h00 * ch->scales[k0][a] +
                                     h10 * ch->scales_out[k0][a] +
                                     h01 * ch->scales[k1][a] +
                                     h11 * ch->scales_in[k1][a];
                    }
                } else {
                    for (int a = 0; a < 3; ++a)
                        jt_s[j][a] = ch->scales[k0][a] * (1.0f - frac) + ch->scales[k1][a] * frac;
                }
            }
        }
    }

    for (uint32_t j = 0; j < nj; ++j) {
        r_gltf_trs_to_mat4(jt_t[j], jt_r[j], jt_s[j], world_mats + (size_t)j * 16u);
    }

    /* Single-pass O(N) topological hierarchy evaluation with explicit cycle detection. */
    memset(state, 0, (size_t)nj * sizeof(state[0]));
    for (uint32_t j = 0; j < nj; ++j) {
        if (state[j] >= 2u) {
            continue;
        }
        uint32_t depth = 0;
        int cur = (int)j;
        while (cur >= 0 && (uint32_t)cur < nj && state[cur] == 0u) {
            state[cur] = 1u;
            chain[depth++] = (uint16_t)cur;
            int p = model->joints[cur].parent;
            if (p < 0 || (uint32_t)p >= nj || p == cur) {
                cur = -1;
                break;
            }
            cur = p;
        }
        const bool cyclic = (cur >= 0 && (uint32_t)cur < nj &&
                             (state[cur] == 1u || state[cur] == 3u));
        while (depth > 0u) {
            uint32_t node = chain[--depth];
            if (cyclic) {
                state[node] = 3u;
            } else {
                int p = model->joints[node].parent;
                if (p >= 0 && (uint32_t)p < nj && p != (int)node && state[p] == 2u) {
                    float local_m[16];
                    memcpy(local_m, world_mats + (size_t)node * 16u, sizeof(local_m));
                    r_gltf_mat4_mul(world_mats + (size_t)p * 16u,
                                    local_m,
                                    world_mats + (size_t)node * 16u);
                }
                state[node] = 2u;
            }
        }
    }
    for (uint32_t j = 0; j < nj; ++j) {
        r_gltf_mat4_mul(world_mats + (size_t)j * 16u,
                        model->joints[j].inv_bind_mat,
                        out_joint_mats + (size_t)j * 16u);
    }
    free(heap_buf);
}

void R_Gltf_EvaluateNodes(const r_gltf_model_t *model,
                          uint32_t anim_index,
                          float time_sec,
                          float *out_node_mats)
{
    if (!model || !model->scene_nodes || model->num_scene_nodes == 0 ||
        model->num_scene_nodes > R_GLTF_MAX_NODES || !out_node_mats) {
        return;
    }
    if (!isfinite(time_sec)) {
        time_sec = 0.0f;
    }
    const uint32_t nn = model->num_scene_nodes;
    enum { R_GLTF_NODE_STACK = 32 };
    vec3_t   stack_t[R_GLTF_NODE_STACK];
    vec4_t   stack_r[R_GLTF_NODE_STACK];
    vec3_t   stack_s[R_GLTF_NODE_STACK];
    uint8_t  stack_state[R_GLTF_NODE_STACK];
    uint16_t stack_chain[R_GLTF_NODE_STACK];

    vec3_t   *nt = stack_t;
    vec4_t   *nr = stack_r;
    vec3_t   *ns = stack_s;
    uint8_t  *state = stack_state;
    uint16_t *chain = stack_chain;
    void     *heap_buf = NULL;

    if (nn > R_GLTF_NODE_STACK) {
        size_t sz_t = (size_t)nn * sizeof(vec3_t);
        size_t sz_r = (size_t)nn * sizeof(vec4_t);
        size_t sz_s = (size_t)nn * sizeof(vec3_t);
        size_t sz_ch = (size_t)nn * sizeof(uint16_t);
        size_t sz_st = (size_t)nn * sizeof(uint8_t);
        heap_buf = malloc(sz_t + sz_r + sz_s + sz_ch + sz_st);
        if (!heap_buf) {
            memset(out_node_mats, 0, (size_t)nn * 16u * sizeof(float));
            for (uint32_t i = 0; i < nn; ++i) {
                float *m = out_node_mats + (size_t)i * 16u;
                m[0] = m[5] = m[10] = m[15] = 1.0f;
            }
            return;
        }
        byte *p = (byte *)heap_buf;
        nr    = (vec4_t *)p;   p += sz_r;
        nt    = (vec3_t *)p;   p += sz_t;
        ns    = (vec3_t *)p;   p += sz_s;
        chain = (uint16_t *)p; p += sz_ch;
        state = (uint8_t *)p;
    }

    for (uint32_t i = 0; i < nn; ++i) {
        VectorCopy(model->scene_nodes[i].translation, nt[i]);
        Vector4Copy(model->scene_nodes[i].rotation, nr[i]);
        VectorCopy(model->scene_nodes[i].scale, ns[i]);
    }

    if (anim_index < model->num_animations && model->animations) {
        const r_gltf_animation_t *anim = &model->animations[anim_index];
        float lt = 0.0f;
        if (anim->duration > 1e-4f) {
            if (time_sec <= 0.0f) {
                lt = 0.0f;
            } else if (time_sec <= anim->duration) {
                lt = time_sec;
            } else {
                lt = fmodf(time_sec, anim->duration);
            }
        }
        for (uint32_t c = 0; c < anim->num_channels; ++c) {
            const r_gltf_anim_channel_t *ch = &anim->channels[c];
            if (ch->node_index < 0 || (uint32_t)ch->node_index >= nn ||
                ch->key_count == 0 || !ch->times) {
                continue;
            }
            const uint32_t n = (uint32_t)ch->node_index;
            uint32_t k0 = 0, k1 = 0;
            float frac = 0.0f;
            float seg_dt = 0.0f;
            if (ch->key_count == 1u || lt <= ch->times[0]) {
                k0 = k1 = 0;
            } else if (lt >= ch->times[ch->key_count - 1u]) {
                k0 = k1 = ch->key_count - 1u;
            } else {
                uint32_t lo = 0, hi = ch->key_count - 1u;
                while (lo + 1u < hi) {
                    uint32_t mid = lo + ((hi - lo) >> 1);
                    if (ch->times[mid] <= lt) lo = mid;
                    else hi = mid;
                }
                k0 = lo;
                k1 = lo + 1u;
                seg_dt = max(ch->times[k1] - ch->times[k0], 1e-5f);
                frac = Q_clipf((lt - ch->times[k0]) / seg_dt, 0.0f, 1.0f);
            }
            if (ch->interpolation == R_GLTF_INTERP_STEP && k0 != k1) {
                frac = 0.0f;
            }
            const bool use_cubic =
                (ch->interpolation == R_GLTF_INTERP_CUBICSPLINE) && (k0 != k1);
            const float s2 = frac * frac;
            const float s3 = s2 * frac;
            const float h00 = 2.0f * s3 - 3.0f * s2 + 1.0f;
            const float h10 = (s3 - 2.0f * s2 + frac) * seg_dt;
            const float h01 = -2.0f * s3 + 3.0f * s2;
            const float h11 = (s3 - s2) * seg_dt;

            if (ch->translations) {
                if (use_cubic && ch->translations_out && ch->translations_in) {
                    for (int a = 0; a < 3; ++a) {
                        nt[n][a] = h00 * ch->translations[k0][a] + h10 * ch->translations_out[k0][a] +
                                   h01 * ch->translations[k1][a] + h11 * ch->translations_in[k1][a];
                    }
                } else {
                    for (int a = 0; a < 3; ++a)
                        nt[n][a] = ch->translations[k0][a] * (1.0f - frac) + ch->translations[k1][a] * frac;
                }
            }
            if (ch->rotations) {
                if (use_cubic && ch->rotations_out && ch->rotations_in) {
                    for (int a = 0; a < 4; ++a) {
                        nr[n][a] = h00 * ch->rotations[k0][a] + h10 * ch->rotations_out[k0][a] +
                                   h01 * ch->rotations[k1][a] + h11 * ch->rotations_in[k1][a];
                    }
                    float ql = sqrtf(nr[n][0] * nr[n][0] + nr[n][1] * nr[n][1] +
                                     nr[n][2] * nr[n][2] + nr[n][3] * nr[n][3]);
                    if (isfinite(ql) && ql > 1e-6f) {
                        nr[n][0] /= ql; nr[n][1] /= ql; nr[n][2] /= ql; nr[n][3] /= ql;
                    } else {
                        Vector4Set(nr[n], 0.0f, 0.0f, 0.0f, 1.0f);
                    }
                } else {
                    r_gltf_quat_slerp(ch->rotations[k0], ch->rotations[k1], frac, nr[n]);
                }
            }
            if (ch->scales) {
                if (use_cubic && ch->scales_out && ch->scales_in) {
                    for (int a = 0; a < 3; ++a) {
                        ns[n][a] = h00 * ch->scales[k0][a] + h10 * ch->scales_out[k0][a] +
                                   h01 * ch->scales[k1][a] + h11 * ch->scales_in[k1][a];
                    }
                } else {
                    for (int a = 0; a < 3; ++a)
                        ns[n][a] = ch->scales[k0][a] * (1.0f - frac) + ch->scales[k1][a] * frac;
                }
            }
        }
    }

    for (uint32_t i = 0; i < nn; ++i) {
        r_gltf_trs_to_mat4(nt[i], nr[i], ns[i], out_node_mats + (size_t)i * 16u);
    }

    memset(state, 0, (size_t)nn * sizeof(state[0]));
    for (uint32_t i = 0; i < nn; ++i) {
        if (state[i] >= 2u) continue;
        uint32_t depth = 0;
        int cur = (int)i;
        while (cur >= 0 && (uint32_t)cur < nn && state[cur] == 0u) {
            state[cur] = 1u;
            chain[depth++] = (uint16_t)cur;
            int p = model->scene_nodes[cur].parent;
            if (p < 0 || (uint32_t)p >= nn || p == cur) {
                cur = -1;
                break;
            }
            cur = p;
        }
        const bool cyclic = (cur >= 0 && (uint32_t)cur < nn &&
                             (state[cur] == 1u || state[cur] == 3u));
        while (depth > 0u) {
            uint32_t node = chain[--depth];
            if (cyclic) {
                state[node] = 3u;
            } else {
                int p = model->scene_nodes[node].parent;
                if (p >= 0 && (uint32_t)p < nn && p != (int)node && state[p] == 2u) {
                    float local_m[16];
                    memcpy(local_m, out_node_mats + (size_t)node * 16u, sizeof(local_m));
                    r_gltf_mat4_mul(out_node_mats + (size_t)p * 16u,
                                    local_m,
                                    out_node_mats + (size_t)node * 16u);
                }
                state[node] = 2u;
            }
        }
    }
    free(heap_buf);
}

int R_Gltf_FindSceneNode(const r_gltf_model_t *model, const char *name)
{
    if (!model || !model->scene_nodes || !name || !name[0]) {
        return -1;
    }
    for (uint32_t i = 0; i < model->num_scene_nodes; ++i) {
        if (model->scene_nodes[i].name[0] && !Q_stricmp(model->scene_nodes[i].name, name)) {
            return (int)i;
        }
    }
    return -1;
}

void R_Gltf_Free(r_gltf_model_t *model)
{
    if (!model) {
        return;
    }
    if (model->primitives) {
        for (uint32_t i = 0; i < model->num_primitives; ++i) {
            free(model->primitives[i].vertices);
            free(model->primitives[i].indices);
        }
        free(model->primitives);
    }
    free(model->materials);
    free(model->joints);
    if (model->animations) {
        for (uint32_t i = 0; i < model->num_animations; ++i) {
            if (model->animations[i].channels) {
                for (uint32_t c = 0; c < model->animations[i].num_channels; ++c) {
                    free(model->animations[i].channels[c].times);
                    free(model->animations[i].channels[c].translations);
                    free(model->animations[i].channels[c].translations_in);
                    free(model->animations[i].channels[c].translations_out);
                    free(model->animations[i].channels[c].rotations);
                    free(model->animations[i].channels[c].rotations_in);
                    free(model->animations[i].channels[c].rotations_out);
                    free(model->animations[i].channels[c].scales);
                    free(model->animations[i].channels[c].scales_in);
                    free(model->animations[i].channels[c].scales_out);
                }
                free(model->animations[i].channels);
            }
        }
        free(model->animations);
    }
    if (model->embedded_images) {
        for (uint32_t i = 0; i < model->num_embedded_images; ++i) {
            free(model->embedded_images[i].data);
        }
        free(model->embedded_images);
    }
    if (model->scene_nodes) {
        for (uint32_t i = 0; i < model->num_scene_nodes; ++i) {
            free(model->scene_nodes[i].instances);
        }
        free(model->scene_nodes);
    }
    free(model->lights);
    free(model->extras_sky_json);
    memset(model, 0, sizeof(*model));
}
