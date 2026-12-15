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

/*
 * O(1) per-searchpath file & extension lookup index (PERF-11).
 *
 * Eliminates OS fopen()/stat() miss storms across loose searchpaths during
 * HD texture, glowmap, companion, script, and audio probing while preserving
 * exact per-searchpath archive precedence. Rebuilt cleanly on FS_Restart and
 * updated/invalidated on writes.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Known fast-probe extension bitmask for stem queries */
typedef enum {
    FS_EXT_BIT_NONE     = 0u,
    FS_EXT_BIT_PCX      = 1u << 0,
    FS_EXT_BIT_WAL      = 1u << 1,
    FS_EXT_BIT_TGA      = 1u << 2,
    FS_EXT_BIT_PNG      = 1u << 3,
    FS_EXT_BIT_JPG      = 1u << 4,
    FS_EXT_BIT_DDS      = 1u << 5,
    FS_EXT_BIT_KTX2     = 1u << 6,
    FS_EXT_BIT_WAV      = 1u << 7,
    FS_EXT_BIT_OGG      = 1u << 8,
    FS_EXT_BIT_MD2      = 1u << 9,
    FS_EXT_BIT_MD3      = 1u << 10,
    FS_EXT_BIT_MD5      = 1u << 11,
    FS_EXT_BIT_SP2      = 1u << 12,
    FS_EXT_BIT_BSP      = 1u << 13,
    FS_EXT_BIT_SCRIPT   = 1u << 14,
    FS_EXT_BIT_ENT      = 1u << 15,
    FS_EXT_BIT_LIT      = 1u << 16,
    FS_EXT_BIT_LIT2     = 1u << 17,
    FS_EXT_BIT_JSON     = 1u << 18,
    FS_EXT_BIT_MAT      = 1u << 19,
    FS_EXT_BIT_RELIGHT  = 1u << 20,
    FS_EXT_BIT_GLB      = 1u << 21,
    FS_EXT_BIT_LMP      = 1u << 22,
    FS_EXT_BIT_BMP      = 1u << 23,
    FS_EXT_BIT_M8       = 1u << 24,
    FS_EXT_BIT_M32      = 1u << 25,
    FS_EXT_BIT_MD5ANIM  = 1u << 26,
    FS_EXT_BIT_MD5SCALE = 1u << 27,
    FS_EXT_BIT_OTHER    = 1u << 31
} fs_ext_bit_t;

typedef struct fs_dir_index_s fs_dir_index_t;

typedef bool (*fs_dir_index_walk_cb_t)(const char *rel_path, size_t len, void *user);

/* Create an empty index (caller may insert entries manually or scan a directory). */
fs_dir_index_t *FS_DirIndex_Create(uint32_t initial_capacity);
void            FS_DirIndex_Destroy(fs_dir_index_t *idx);
void            FS_DirIndex_Clear(fs_dir_index_t *idx);

/* Recursively scan a host directory tree into the index (max_depth prevents symlink loops). */
bool            FS_DirIndex_ScanDirectory(fs_dir_index_t *idx, const char *root_dir, int max_depth);

/* Insert a normalized or unnormalized relative path (e.g. "textures/e1u1/wall.dds"). */
bool            FS_DirIndex_Insert(fs_dir_index_t *idx, const char *rel_path);

/* O(1) exact relative-path lookup (case-insensitive, '/' and '\' normalized). */
bool            FS_DirIndex_Contains(const fs_dir_index_t *idx, const char *rel_path);

/* Pre-normalize and hash once so lookups across multiple searchpaths avoid redundant work. */
size_t          FS_DirIndex_NormalizeAndHash(const char *rel_path, char *out_norm, size_t out_cap, uint64_t *out_hash);
uint64_t        FS_DirIndex_HashPreNormalized(const char *norm, size_t len);
bool            FS_DirIndex_ContainsPrehashed(const fs_dir_index_t *idx, const char *norm, size_t len, uint64_t hash);

/* O(1) stem lookup returning bitmask of fs_ext_bit_t extensions present for `stem` (path without extension). */
uint32_t        FS_DirIndex_QueryStemExts(const fs_dir_index_t *idx, const char *stem);
uint32_t        FS_DirIndex_QueryStemExtsPrehashed(const fs_dir_index_t *idx, const char *norm_stem, size_t len, uint64_t hash);

/* O(1) OR of all extension bits present anywhere in the index. */
uint32_t        FS_DirIndex_AllExtMask(const fs_dir_index_t *idx);

/* Zero-allocation iteration over all indexed relative paths. Return false from cb to stop early. */
void            FS_DirIndex_Walk(const fs_dir_index_t *idx, fs_dir_index_walk_cb_t cb, void *user);

/* Helper mapping an extension string (with or without leading '.') to fs_ext_bit_t. */
uint32_t        FS_DirIndex_ExtBit(const char *ext);

uint32_t        FS_DirIndex_Count(const fs_dir_index_t *idx);
bool            FS_DirIndex_IsValid(const fs_dir_index_t *idx);
void            FS_DirIndex_Invalidate(fs_dir_index_t *idx);

#ifdef __cplusplus
}
#endif
