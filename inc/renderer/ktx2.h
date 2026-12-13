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
 * Bounds-checked KTX2 container parser (PERF-11).
 * Supports uncompressed RGBA8 and GPU block-compressed BC1-BC7 2D textures
 * with full pre-authored mip chains and optional ZLIB supercompression.
 */

#pragma once

#include "shared/shared.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R_KTX2_MAX_MIP_LEVELS 16u

typedef enum {
    R_TEX_FMT_UNKNOWN   = 0,
    R_TEX_FMT_RGBA8     = 1,
    R_TEX_FMT_BC1_RGB   = 2,
    R_TEX_FMT_BC1_RGBA  = 3,
    R_TEX_FMT_BC2       = 4,
    R_TEX_FMT_BC3       = 5,
    R_TEX_FMT_BC4_UNORM = 6,
    R_TEX_FMT_BC5_UNORM = 7,
    R_TEX_FMT_BC6H_UF16 = 8,
    R_TEX_FMT_BC6H_SF16 = 9,
    R_TEX_FMT_BC7       = 10
} r_tex_compressed_fmt_t;

typedef struct {
    uint32_t    width;
    uint32_t    height;
    size_t      offset; /* byte offset into payload->data */
    size_t      size;   /* byte length of this mip level */
} r_tex_mip_level_t;

typedef struct {
    r_tex_compressed_fmt_t  format;
    bool                    is_srgb;
    bool                    has_alpha;
    uint32_t                width;
    uint32_t                height;
    uint32_t                mip_count;
    r_tex_mip_level_t       mips[R_KTX2_MAX_MIP_LEVELS];
    byte                   *data;       /* owned contiguous payload buffer */
    size_t                  data_size;
} r_compressed_image_t;

/* Query helpers for BCn / compressed formats */
bool     R_CompressedFormat_IsBC(r_tex_compressed_fmt_t fmt);
uint32_t R_CompressedFormat_BlockBytes(r_tex_compressed_fmt_t fmt);
bool     R_CompressedFormat_CalcMipSize(r_tex_compressed_fmt_t fmt,
                                        uint32_t width, uint32_t height,
                                        size_t *out_bytes);

/* Free an owned r_compressed_image_t payload (using the matching free fn or Z_Free). */
void R_FreeCompressedImage(r_compressed_image_t *img, void (*free_fn)(void *));

/* Parse KTX2 into r_compressed_image_t (retaining all valid pre-authored mip levels). */
int R_ParseKTX2(const byte *rawdata, size_t rawlen,
                r_compressed_image_t *out_img,
                void *(*alloc_fn)(size_t),
                void (*free_fn)(void *));

/* Software decode a compressed image mip 0 to RGBA8 fallback (supports RGBA8, BC1-BC5, BC6H, BC7). */
int R_DecodeCompressedToRGBA(const r_compressed_image_t *img,
                             byte **out_rgba,
                             bool *out_has_alpha,
                             void *(*alloc_fn)(size_t));

#ifdef __cplusplus
}
#endif
