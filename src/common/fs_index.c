/*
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

#include "common/fs_index.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#define FS_INDEX_MAX_PATH 512u
#define FS_INDEX_MAX_CAP (1u << 26)
#define FS_INDEX_FNV_OFFSET UINT64_C(14695981039346656037)

/* Store only the low hash bits used for probing. Always compare the complete
   key on a match. A zero length marks an unused slot in either table. */
typedef struct {
    uint32_t hash;
    uint32_t str_offset;
    uint32_t str_len;
} fs_path_slot_t;

typedef struct {
    uint32_t hash;
    uint32_t str_offset;
    uint32_t str_len;
    uint32_t ext_mask;
} fs_stem_slot_t;

struct fs_dir_index_s {
    fs_path_slot_t *path_slots;
    uint32_t        path_cap;
    uint32_t        path_count;

    fs_stem_slot_t *stem_slots;
    uint32_t        stem_cap;
    uint32_t        stem_count;

    char           *str_pool;
    size_t          str_used;
    size_t          str_cap;

    uint32_t        all_ext_mask;
    bool            valid;
    bool            incomplete;
};

static uint64_t fs_idx_hash_extend(uint64_t h, const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)(unsigned char)s[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static uint64_t fs_idx_hash_bytes(const char *s, size_t len)
{
    uint64_t h = fs_idx_hash_extend(FS_INDEX_FNV_OFFSET, s, len);
    return h ? h : 1u;
}

static size_t fs_idx_normalize(const char *in, char *out, size_t out_size)
{
    if (!in || !out || out_size < 2) {
        return 0;
    }
    while (*in == '/' || *in == '\\') {
        in++;
    }
    size_t n = 0;
    while (*in && n + 1 < out_size) {
        unsigned char c = (unsigned char)*in++;
        if (c == '\\') {
            c = '/';
        } else if (c >= 'A' && c <= 'Z') {
            c = (unsigned char)(c - 'A' + 'a');
        }
        if (c == '/' && n > 0 && out[n - 1] == '/') {
            continue;
        }
        out[n++] = (char)c;
    }
    if (*in) {
        out[0] = '\0';
        return 0;
    }
    out[n] = '\0';
    return n;
}

static inline unsigned char fs_idx_ascii_lower(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c - 'A' + 'a') : c;
}

static bool fs_idx_str_eq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        if (fs_idx_ascii_lower((unsigned char)*a++) != fs_idx_ascii_lower((unsigned char)*b++)) {
            return false;
        }
    }
    return *a == '\0' && *b == '\0';
}

uint32_t FS_DirIndex_ExtBit(const char *ext)
{
    if (!ext || !*ext) {
        return FS_EXT_BIT_NONE;
    }
    if (*ext == '.') {
        ext++;
    }
    unsigned char c0 = fs_idx_ascii_lower((unsigned char)ext[0]);
    switch (c0) {
    case 'p':
        if (fs_idx_str_eq_ci(ext, "png")) return FS_EXT_BIT_PNG;
        if (fs_idx_str_eq_ci(ext, "pcx")) return FS_EXT_BIT_PCX;
        break;
    case 'w':
        if (fs_idx_str_eq_ci(ext, "wal")) return FS_EXT_BIT_WAL;
        if (fs_idx_str_eq_ci(ext, "wav")) return FS_EXT_BIT_WAV;
        break;
    case 't':
        if (fs_idx_str_eq_ci(ext, "tga")) return FS_EXT_BIT_TGA;
        break;
    case 'j':
        if (fs_idx_str_eq_ci(ext, "jpg") || fs_idx_str_eq_ci(ext, "jpeg")) return FS_EXT_BIT_JPG;
        if (fs_idx_str_eq_ci(ext, "json")) return FS_EXT_BIT_JSON;
        break;
    case 'd':
        if (fs_idx_str_eq_ci(ext, "dds")) return FS_EXT_BIT_DDS;
        break;
    case 'k':
        if (fs_idx_str_eq_ci(ext, "ktx2")) return FS_EXT_BIT_KTX2;
        break;
    case 'o':
        if (fs_idx_str_eq_ci(ext, "ogg")) return FS_EXT_BIT_OGG;
        break;
    case 'm':
        if (fs_idx_str_eq_ci(ext, "mat")) return FS_EXT_BIT_MAT;
        if (fs_idx_str_eq_ci(ext, "md2")) return FS_EXT_BIT_MD2;
        if (fs_idx_str_eq_ci(ext, "md3")) return FS_EXT_BIT_MD3;
        if (fs_idx_str_eq_ci(ext, "md5mesh") || fs_idx_str_eq_ci(ext, "md5")) return FS_EXT_BIT_MD5;
        if (fs_idx_str_eq_ci(ext, "md5anim")) return FS_EXT_BIT_MD5ANIM;
        if (fs_idx_str_eq_ci(ext, "md5scale")) return FS_EXT_BIT_MD5SCALE;
        if (fs_idx_str_eq_ci(ext, "m8")) return FS_EXT_BIT_M8;
        if (fs_idx_str_eq_ci(ext, "m32")) return FS_EXT_BIT_M32;
        break;
    case 's':
        if (fs_idx_str_eq_ci(ext, "sp2")) return FS_EXT_BIT_SP2;
        if (fs_idx_str_eq_ci(ext, "script")) return FS_EXT_BIT_SCRIPT;
        break;
    case 'b':
        if (fs_idx_str_eq_ci(ext, "bsp")) return FS_EXT_BIT_BSP;
        if (fs_idx_str_eq_ci(ext, "bmp")) return FS_EXT_BIT_BMP;
        break;
    case 'e':
        if (fs_idx_str_eq_ci(ext, "ent")) return FS_EXT_BIT_ENT;
        break;
    case 'l':
        if (fs_idx_str_eq_ci(ext, "lit")) return FS_EXT_BIT_LIT;
        if (fs_idx_str_eq_ci(ext, "lit2")) return FS_EXT_BIT_LIT2;
        if (fs_idx_str_eq_ci(ext, "lmp")) return FS_EXT_BIT_LMP;
        break;
    case 'r':
        if (fs_idx_str_eq_ci(ext, "relight")) return FS_EXT_BIT_RELIGHT;
        break;
    case 'g':
        if (fs_idx_str_eq_ci(ext, "glb") || fs_idx_str_eq_ci(ext, "gltf")) return FS_EXT_BIT_GLB;
        break;
    default:
        break;
    }
    return FS_EXT_BIT_OTHER;
}

static uint32_t fs_idx_pow2(uint32_t v)
{
    uint32_t p = 64u;
    while (p < v && p < FS_INDEX_MAX_CAP) {
        p <<= 1;
    }
    return p;
}

static bool fs_idx_pool_append(fs_dir_index_t *idx, const char *s, size_t len, uint32_t *out_ofs)
{
    /* The table uses 32-bit offsets even on 64-bit hosts. */
    if (idx->str_used > UINT32_MAX - len - 1u)
        return false;
    if (idx->str_used + len + 1u > idx->str_cap) {
        size_t new_cap = idx->str_cap ? idx->str_cap : 4096u;
        while (new_cap < idx->str_used + len + 1u)
            new_cap = new_cap > UINT32_MAX / 2u ? UINT32_MAX : new_cap * 2u;
        char *grown = (char *)realloc(idx->str_pool, new_cap);
        if (!grown) {
            return false;
        }
        idx->str_pool = grown;
        idx->str_cap = new_cap;
    }
    *out_ofs = (uint32_t)idx->str_used;
    memcpy(idx->str_pool + idx->str_used, s, len);
    idx->str_pool[idx->str_used + len] = '\0';
    idx->str_used += len + 1u;
    return true;
}

static bool fs_idx_rehash_paths(fs_dir_index_t *idx, uint32_t new_cap)
{
    if (new_cap > FS_INDEX_MAX_CAP)
        return false;
    fs_path_slot_t *ns = (fs_path_slot_t *)calloc(new_cap, sizeof(*ns));
    if (!ns) {
        return false;
    }
    uint32_t mask = new_cap - 1u;
    for (uint32_t i = 0; i < idx->path_cap; i++) {
        if (!idx->path_slots[i].str_len) continue;
        uint32_t pos = idx->path_slots[i].hash & mask;
        while (ns[pos].str_len) {
            pos = (pos + 1u) & mask;
        }
        ns[pos] = idx->path_slots[i];
    }
    free(idx->path_slots);
    idx->path_slots = ns;
    idx->path_cap = new_cap;
    return true;
}

static bool fs_idx_rehash_stems(fs_dir_index_t *idx, uint32_t new_cap)
{
    if (new_cap > FS_INDEX_MAX_CAP)
        return false;
    fs_stem_slot_t *ns = (fs_stem_slot_t *)calloc(new_cap, sizeof(*ns));
    if (!ns) {
        return false;
    }
    uint32_t mask = new_cap - 1u;
    for (uint32_t i = 0; i < idx->stem_cap; i++) {
        if (!idx->stem_slots[i].str_len) continue;
        uint32_t pos = idx->stem_slots[i].hash & mask;
        while (ns[pos].str_len) {
            pos = (pos + 1u) & mask;
        }
        ns[pos] = idx->stem_slots[i];
    }
    free(idx->stem_slots);
    idx->stem_slots = ns;
    idx->stem_cap = new_cap;
    return true;
}

fs_dir_index_t *FS_DirIndex_Create(uint32_t initial_capacity)
{
    if (initial_capacity > FS_INDEX_MAX_CAP)
        return NULL;
    fs_dir_index_t *idx = (fs_dir_index_t *)calloc(1, sizeof(*idx));
    if (!idx) {
        return NULL;
    }
    uint32_t cap = fs_idx_pow2(initial_capacity ? initial_capacity : 256u);
    idx->path_slots = (fs_path_slot_t *)calloc(cap, sizeof(*idx->path_slots));
    idx->stem_slots = (fs_stem_slot_t *)calloc(cap, sizeof(*idx->stem_slots));
    if (!idx->path_slots || !idx->stem_slots) {
        FS_DirIndex_Destroy(idx);
        return NULL;
    }
    idx->path_cap = cap;
    idx->stem_cap = cap;
    idx->valid = true;
    return idx;
}

void FS_DirIndex_Destroy(fs_dir_index_t *idx)
{
    if (!idx) {
        return;
    }
    free(idx->path_slots);
    free(idx->stem_slots);
    free(idx->str_pool);
    free(idx);
}

void FS_DirIndex_Clear(fs_dir_index_t *idx)
{
    if (!idx) {
        return;
    }
    if (idx->path_slots) {
        memset(idx->path_slots, 0, (size_t)idx->path_cap * sizeof(*idx->path_slots));
    }
    if (idx->stem_slots) {
        memset(idx->stem_slots, 0, (size_t)idx->stem_cap * sizeof(*idx->stem_slots));
    }
    idx->path_count = 0;
    idx->stem_count = 0;
    idx->str_used = 0;
    idx->all_ext_mask = FS_EXT_BIT_NONE;
    idx->valid = true;
    idx->incomplete = false;
}

bool FS_DirIndex_Insert(fs_dir_index_t *idx, const char *rel_path)
{
    if (!idx || !idx->valid || !rel_path || !*rel_path)
        return false;

    char norm[FS_INDEX_MAX_PATH];
    size_t len = fs_idx_normalize(rel_path, norm, sizeof(norm));
    if (!len)
        return false;

    /* Hash the shared prefix once. Dots in directory names are not extensions. */
    const char *dot = strrchr(norm, '.');
    size_t stem_len = (dot && !strchr(dot, '/')) ? (size_t)(dot - norm) : 0;
    uint64_t prefix = fs_idx_hash_extend(FS_INDEX_FNV_OFFSET, norm, stem_len);
    uint64_t full = fs_idx_hash_extend(prefix, norm + stem_len, len - stem_len);
    uint32_t h = full ? (uint32_t)full : 1u;
    uint32_t mask = idx->path_cap - 1u;
    uint32_t pos = h & mask;
    while (idx->path_slots[pos].str_len) {
        const fs_path_slot_t *slot = &idx->path_slots[pos];
        if (slot->hash == h && slot->str_len == len &&
            !memcmp(idx->str_pool + slot->str_offset, norm, len))
            return true;
        pos = (pos + 1u) & mask;
    }

    /* Reserve both tables before publishing a path. A failed stem allocation
       must not leave a valid-looking index that hides the new extension. */
    if ((idx->path_count + 1u) * 10u >= idx->path_cap * 7u) {
        if (!fs_idx_rehash_paths(idx, idx->path_cap * 2u))
            return false;
        mask = idx->path_cap - 1u;
        pos = h & mask;
        while (idx->path_slots[pos].str_len)
            pos = (pos + 1u) & mask;
    }
    uint32_t ext_bit = stem_len ? FS_DirIndex_ExtBit(dot + 1) : FS_EXT_BIT_NONE;
    if (ext_bit && (idx->stem_count + 1u) * 10u >= idx->stem_cap * 7u &&
        !fs_idx_rehash_stems(idx, idx->stem_cap * 2u))
        return false;

    uint32_t offset;
    if (!fs_idx_pool_append(idx, norm, len, &offset))
        return false;
    idx->path_slots[pos] = (fs_path_slot_t){ h, offset, (uint32_t)len };
    idx->path_count++;

    if (ext_bit) {
        idx->all_ext_mask |= ext_bit;
        uint32_t sh = prefix ? (uint32_t)prefix : 1u;
        uint32_t smask = idx->stem_cap - 1u;
        uint32_t spos = sh & smask;
        while (idx->stem_slots[spos].str_len) {
            fs_stem_slot_t *slot = &idx->stem_slots[spos];
            if (slot->hash == sh && slot->str_len == stem_len &&
                !memcmp(idx->str_pool + slot->str_offset, norm, stem_len)) {
                slot->ext_mask |= ext_bit;
                return true;
            }
            spos = (spos + 1u) & smask;
        }
        idx->stem_slots[spos] = (fs_stem_slot_t){ sh, offset, (uint32_t)stem_len, ext_bit };
        idx->stem_count++;
    }
    return true;
}

size_t FS_DirIndex_NormalizeAndHash(const char *rel_path, char *out_norm, size_t out_cap, uint64_t *out_hash)
{
    if (!rel_path || !*rel_path || !out_norm || out_cap == 0) {
        if (out_hash) *out_hash = 0;
        return 0;
    }
    size_t len = fs_idx_normalize(rel_path, out_norm, out_cap);
    if (out_hash) {
        *out_hash = len ? fs_idx_hash_bytes(out_norm, len) : 0;
    }
    return len;
}

uint64_t FS_DirIndex_HashPreNormalized(const char *norm, size_t len)
{
    if (!norm || len == 0) {
        return 0;
    }
    return fs_idx_hash_bytes(norm, len);
}

bool FS_DirIndex_ContainsPrehashed(const fs_dir_index_t *idx, const char *norm, size_t len, uint64_t hash)
{
    if (!idx || !idx->valid || !idx->path_count || !norm || len == 0) {
        return false;
    }
    uint32_t mask = idx->path_cap - 1u;
    uint32_t pos = (uint32_t)hash & mask;
    for (uint32_t probe = 0; probe < idx->path_cap; probe++) {
        const fs_path_slot_t *slot = &idx->path_slots[pos];
        if (!slot->str_len) {
            return false;
        }
        if (slot->hash == (uint32_t)hash && slot->str_len == len &&
            memcmp(idx->str_pool + slot->str_offset, norm, len) == 0) {
            return true;
        }
        pos = (pos + 1u) & mask;
    }
    return false;
}

bool FS_DirIndex_Contains(const fs_dir_index_t *idx, const char *rel_path)
{
    if (!idx || !idx->valid || !idx->path_count || !rel_path || !*rel_path) {
        return false;
    }
    char norm[FS_INDEX_MAX_PATH];
    uint64_t h = 0;
    size_t len = FS_DirIndex_NormalizeAndHash(rel_path, norm, sizeof(norm), &h);
    if (len == 0) {
        return false;
    }
    return FS_DirIndex_ContainsPrehashed(idx, norm, len, h);
}

uint32_t FS_DirIndex_QueryStemExtsPrehashed(const fs_dir_index_t *idx, const char *norm_stem, size_t len, uint64_t sh)
{
    if (!idx || !idx->valid || !idx->stem_count || !norm_stem || len == 0) {
        return FS_EXT_BIT_NONE;
    }
    uint32_t smask = idx->stem_cap - 1u;
    uint32_t spos = (uint32_t)sh & smask;
    for (uint32_t probe = 0; probe < idx->stem_cap; probe++) {
        const fs_stem_slot_t *ss = &idx->stem_slots[spos];
        if (!ss->str_len) {
            return FS_EXT_BIT_NONE;
        }
        if (ss->hash == (uint32_t)sh && ss->str_len == len &&
            memcmp(idx->str_pool + ss->str_offset, norm_stem, len) == 0) {
            return ss->ext_mask;
        }
        spos = (spos + 1u) & smask;
    }
    return FS_EXT_BIT_NONE;
}

uint32_t FS_DirIndex_QueryStemExts(const fs_dir_index_t *idx, const char *stem)
{
    if (!idx || !idx->valid || !idx->stem_count || !stem || !*stem) {
        return FS_EXT_BIT_NONE;
    }
    char norm[FS_INDEX_MAX_PATH];
    size_t len = fs_idx_normalize(stem, norm, sizeof(norm));
    if (len == 0) {
        return FS_EXT_BIT_NONE;
    }
    uint64_t sh = fs_idx_hash_bytes(norm, len);
    return FS_DirIndex_QueryStemExtsPrehashed(idx, norm, len, sh);
}

uint32_t FS_DirIndex_AllExtMask(const fs_dir_index_t *idx)
{
    if (!idx || !idx->valid) {
        return UINT32_MAX;
    }
    return idx->all_ext_mask;
}

void FS_DirIndex_Walk(const fs_dir_index_t *idx, fs_dir_index_walk_cb_t cb, void *user)
{
    if (!idx || !idx->valid || !idx->path_count || !cb) {
        return;
    }
    /* The pool contains exactly one NUL-terminated string per unique key.
       Walk it sequentially instead of chasing offsets through sparse slots. */
    for (size_t offset = 0; offset < idx->str_used; ) {
        const char *path = idx->str_pool + offset;
        size_t len = strlen(path);
        if (!cb(path, len, user)) {
            return;
        }
        offset += len + 1u;
    }
}

typedef struct {
    char *abs_dir;
    char *rel_prefix;
    int   depth_remaining;
} fs_idx_scan_item_t;

static bool fs_idx_push_work(fs_idx_scan_item_t **stack, size_t *count, size_t *cap,
                             const char *abs_dir, const char *rel_prefix, int depth_remaining)
{
    if (*count >= *cap) {
        if (*cap > SIZE_MAX / sizeof(**stack) / 2u)
            return false;
        size_t new_cap = (*cap == 0) ? 64u : (*cap * 2u);
        fs_idx_scan_item_t *grown = (fs_idx_scan_item_t *)realloc(*stack, new_cap * sizeof(*grown));
        if (!grown) {
            return false;
        }
        *stack = grown;
        *cap = new_cap;
    }
    size_t abs_len = strlen(abs_dir) + 1u;
    size_t rel_len = strlen(rel_prefix) + 1u;
    if (abs_len > SIZE_MAX - rel_len)
        return false;
    char *abs_copy = (char *)malloc(abs_len + rel_len);
    if (!abs_copy)
        return false;
    char *rel_copy = abs_copy + abs_len;
    memcpy(abs_copy, abs_dir, abs_len);
    memcpy(rel_copy, rel_prefix, rel_len);
    (*stack)[*count].abs_dir = abs_copy;
    (*stack)[*count].rel_prefix = rel_copy;
    (*stack)[*count].depth_remaining = depth_remaining;
    (*count)++;
    return true;
}

static void fs_idx_scan_iterative(fs_dir_index_t *idx,
                                  const char *root_dir,
                                  int max_depth)
{
    char *pattern_buf = (char *)malloc(1024u);
    char *child_abs = (char *)malloc(1024u);
    char *child_rel = (char *)malloc(FS_INDEX_MAX_PATH);
    if (!pattern_buf || !child_abs || !child_rel) {
        free(pattern_buf);
        free(child_abs);
        free(child_rel);
        idx->incomplete = true;
        return;
    }

    fs_idx_scan_item_t *stack = NULL;
    size_t stack_count = 0u;
    size_t stack_cap = 0u;
    if (!fs_idx_push_work(&stack, &stack_count, &stack_cap, root_dir, "", max_depth)) {
        free(stack);
        free(pattern_buf);
        free(child_abs);
        free(child_rel);
        idx->incomplete = true;
        return;
    }

    while (stack_count > 0u && !idx->incomplete) {
        fs_idx_scan_item_t cur = stack[--stack_count];
#ifdef _WIN32
        int pn = snprintf(pattern_buf, 1024u, "%s\\*", cur.abs_dir);
        if (pn <= 0 || (size_t)pn >= 1024u) {
            idx->incomplete = true;
            free(cur.abs_dir);
            continue;
        }
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pattern_buf, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.cFileName[0] == '.' &&
                    (fd.cFileName[1] == '\0' || (fd.cFileName[1] == '.' && fd.cFileName[2] == '\0'))) {
                    continue;
                }
                int rn = cur.rel_prefix[0]
                    ? snprintf(child_rel, FS_INDEX_MAX_PATH, "%s/%s", cur.rel_prefix, fd.cFileName)
                    : snprintf(child_rel, FS_INDEX_MAX_PATH, "%s", fd.cFileName);
                if (rn <= 0 || (size_t)rn >= FS_INDEX_MAX_PATH) {
                    idx->incomplete = true;
                    continue;
                }
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    if (strcmp(fd.cFileName, ".git") == 0) {
                        continue;
                    }
                    if (cur.depth_remaining > 0) {
                        int an = snprintf(child_abs, 1024u, "%s\\%s", cur.abs_dir, fd.cFileName);
                        if (an > 0 && (size_t)an < 1024u) {
                            if (!fs_idx_push_work(&stack, &stack_count, &stack_cap,
                                                  child_abs, child_rel, cur.depth_remaining - 1)) {
                                idx->incomplete = true;
                            }
                        } else {
                            idx->incomplete = true;
                        }
                    } else {
                        idx->incomplete = true;
                    }
                } else {
                    if (!FS_DirIndex_Insert(idx, child_rel)) {
                        idx->incomplete = true;
                    }
                }
            } while (!idx->incomplete && FindNextFileA(h, &fd));
            if (!idx->incomplete && GetLastError() != ERROR_NO_MORE_FILES)
                idx->incomplete = true;
            FindClose(h);
        } else {
            /* An empty directory or a not-yet-created writable search root
               is normal. Other errors require ordinary filesystem probes. */
            DWORD error = GetLastError();
            DWORD attr = GetFileAttributesA(cur.abs_dir);
            DWORD attr_error = GetLastError();
            bool empty = error == ERROR_FILE_NOT_FOUND && attr != INVALID_FILE_ATTRIBUTES &&
                         (attr & FILE_ATTRIBUTE_DIRECTORY);
            bool missing_root = !cur.rel_prefix[0] && attr == INVALID_FILE_ATTRIBUTES &&
                                (error == ERROR_PATH_NOT_FOUND || error == ERROR_FILE_NOT_FOUND) &&
                                (attr_error == ERROR_PATH_NOT_FOUND || attr_error == ERROR_FILE_NOT_FOUND);
            if (!empty && !missing_root)
                idx->incomplete = true;
        }
#else
        DIR *dir = opendir(cur.abs_dir);
        if (dir) {
            while (!idx->incomplete) {
                errno = 0;
                struct dirent *ent = readdir(dir);
                if (!ent) {
                    if (errno)
                        idx->incomplete = true;
                    break;
                }
                if (ent->d_name[0] == '.' &&
                    (ent->d_name[1] == '\0' || (ent->d_name[1] == '.' && ent->d_name[2] == '\0'))) {
                    continue;
                }
                int an = snprintf(child_abs, 1024u, "%s/%s", cur.abs_dir, ent->d_name);
                if (an <= 0 || (size_t)an >= 1024u) {
                    idx->incomplete = true;
                    continue;
                }
                int rn = cur.rel_prefix[0]
                    ? snprintf(child_rel, FS_INDEX_MAX_PATH, "%s/%s", cur.rel_prefix, ent->d_name)
                    : snprintf(child_rel, FS_INDEX_MAX_PATH, "%s", ent->d_name);
                if (rn <= 0 || (size_t)rn >= FS_INDEX_MAX_PATH) {
                    idx->incomplete = true;
                    continue;
                }

#if defined(DT_DIR) && defined(DT_REG) && defined(DT_UNKNOWN) && defined(DT_LNK)
                if (ent->d_type == DT_DIR) {
                    if (strcmp(ent->d_name, ".git") == 0) {
                        continue;
                    }
                    if (cur.depth_remaining > 0) {
                        if (!fs_idx_push_work(&stack, &stack_count, &stack_cap,
                                              child_abs, child_rel, cur.depth_remaining - 1)) {
                            idx->incomplete = true;
                        }
                    } else {
                        idx->incomplete = true;
                    }
                    continue;
                }
                if (ent->d_type == DT_REG) {
                    if (!FS_DirIndex_Insert(idx, child_rel)) {
                        idx->incomplete = true;
                    }
                    continue;
                }
                if (ent->d_type != DT_UNKNOWN && ent->d_type != DT_LNK) {
                    continue;
                }
#endif
                struct stat st;
                if (stat(child_abs, &st) != 0) {
                    if (errno != ENOENT)
                        idx->incomplete = true;
                    continue;
                }
                if (S_ISDIR(st.st_mode)) {
                    if (strcmp(ent->d_name, ".git") == 0) {
                        continue;
                    }
                    if (cur.depth_remaining > 0) {
                        if (!fs_idx_push_work(&stack, &stack_count, &stack_cap,
                                              child_abs, child_rel, cur.depth_remaining - 1)) {
                            idx->incomplete = true;
                        }
                    } else {
                        idx->incomplete = true;
                    }
                } else if (S_ISREG(st.st_mode)) {
                    if (!FS_DirIndex_Insert(idx, child_rel)) {
                        idx->incomplete = true;
                    }
                }
            }
            closedir(dir);
        } else if (errno != ENOENT || cur.rel_prefix[0]) {
            idx->incomplete = true;
        }
#endif
        free(cur.abs_dir);
    }

    while (stack_count)
        free(stack[--stack_count].abs_dir);
    free(stack);
    free(pattern_buf);
    free(child_abs);
    free(child_rel);
}

bool FS_DirIndex_ScanDirectory(fs_dir_index_t *idx, const char *root_dir, int max_depth)
{
    if (!idx || !root_dir || !*root_dir) {
        FS_DirIndex_Invalidate(idx);
        return false;
    }
    FS_DirIndex_Clear(idx);
    if (max_depth < 0) {
        max_depth = 12;
    }
    fs_idx_scan_iterative(idx, root_dir, max_depth);
    idx->valid = !idx->incomplete;
    return idx->valid;
}

uint32_t FS_DirIndex_Count(const fs_dir_index_t *idx)
{
    return idx ? idx->path_count : 0u;
}

bool FS_DirIndex_IsValid(const fs_dir_index_t *idx)
{
    return idx && idx->valid;
}

void FS_DirIndex_Invalidate(fs_dir_index_t *idx)
{
    if (idx) {
        idx->valid = false;
    }
}
