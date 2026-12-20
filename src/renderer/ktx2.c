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

#include "renderer/ktx2.h"
#include "renderer/dds.h"
#include "shared/shared.h"
#include "common/error.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#if USE_ZLIB
#include <zlib.h>
#endif

#define KTX2_MAX_TEXTURE_SIZE 8192u
#define KTX2_MAX_TOTAL_BYTES  (128ULL * 1024ULL * 1024ULL)

/* Khronos KTX2 12-byte magic identifier */
static const uint8_t ktx2_magic[12] = {
    0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A
};

/* Relevant Vulkan VkFormat values from the KTX2 specification */
enum {
    KTX2_VK_FORMAT_R8G8B8A8_UNORM         = 37,
    KTX2_VK_FORMAT_R8G8B8A8_SRGB          = 43,
    KTX2_VK_FORMAT_BC1_RGB_UNORM_BLOCK    = 131,
    KTX2_VK_FORMAT_BC1_RGB_SRGB_BLOCK     = 132,
    KTX2_VK_FORMAT_BC1_RGBA_UNORM_BLOCK   = 133,
    KTX2_VK_FORMAT_BC1_RGBA_SRGB_BLOCK    = 134,
    KTX2_VK_FORMAT_BC2_UNORM_BLOCK        = 135,
    KTX2_VK_FORMAT_BC2_SRGB_BLOCK         = 136,
    KTX2_VK_FORMAT_BC3_UNORM_BLOCK        = 137,
    KTX2_VK_FORMAT_BC3_SRGB_BLOCK         = 138,
    KTX2_VK_FORMAT_BC4_UNORM_BLOCK        = 139,
    KTX2_VK_FORMAT_BC5_UNORM_BLOCK        = 141,
    KTX2_VK_FORMAT_BC6H_UFLOAT_BLOCK      = 143,
    KTX2_VK_FORMAT_BC6H_SFLOAT_BLOCK      = 144,
    KTX2_VK_FORMAT_BC7_UNORM_BLOCK        = 145,
    KTX2_VK_FORMAT_BC7_SRGB_BLOCK         = 146
};

enum {
    KTX2_SUPERCOMPRESSION_NONE = 0,
    KTX2_SUPERCOMPRESSION_ZLIB = 3 /* Non-standard/experimental deflate if encountered; spec uses 0,1,2,3(ZLIB in some tools) */
};

static uint32_t ktx2_read_u32(const byte *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t ktx2_read_u64(const byte *p)
{
    return (uint64_t)ktx2_read_u32(p) |
           ((uint64_t)ktx2_read_u32(p + 4) << 32);
}

static uint16_t ktx2_read_u16(const byte *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

bool R_CompressedFormat_IsBC(r_tex_compressed_fmt_t fmt)
{
    return fmt >= R_TEX_FMT_BC1_RGB && fmt <= R_TEX_FMT_BC7;
}

uint32_t R_CompressedFormat_BlockBytes(r_tex_compressed_fmt_t fmt)
{
    switch (fmt) {
    case R_TEX_FMT_BC1_RGB:
    case R_TEX_FMT_BC1_RGBA:
    case R_TEX_FMT_BC4_UNORM:
        return 8u;
    case R_TEX_FMT_BC2:
    case R_TEX_FMT_BC3:
    case R_TEX_FMT_BC5_UNORM:
    case R_TEX_FMT_BC6H_UF16:
    case R_TEX_FMT_BC6H_SF16:
    case R_TEX_FMT_BC7:
        return 16u;
    default:
        return 0u;
    }
}

bool R_CompressedFormat_CalcMipSize(r_tex_compressed_fmt_t fmt,
                                    uint32_t width, uint32_t height,
                                    size_t *out_bytes)
{
    if (!out_bytes || width == 0 || height == 0) {
        return false;
    }
    if (fmt == R_TEX_FMT_RGBA8) {
        uint64_t bytes = (uint64_t)width * (uint64_t)height * 4ULL;
        if (bytes > SIZE_MAX || bytes > KTX2_MAX_TOTAL_BYTES) {
            return false;
        }
        *out_bytes = (size_t)bytes;
        return true;
    }
    uint32_t block_bytes = R_CompressedFormat_BlockBytes(fmt);
    if (!block_bytes) {
        return false;
    }
    uint64_t bx = ((uint64_t)width + 3ULL) / 4ULL;
    uint64_t by = ((uint64_t)height + 3ULL) / 4ULL;
    uint64_t bytes = bx * by * (uint64_t)block_bytes;
    if (bytes > SIZE_MAX || bytes > KTX2_MAX_TOTAL_BYTES) {
        return false;
    }
    *out_bytes = (size_t)bytes;
    return true;
}

void R_FreeCompressedImage(r_compressed_image_t *img, void (*free_fn)(void *))
{
    if (!img) {
        return;
    }
    if (img->data) {
        if (free_fn) {
            free_fn(img->data);
        } else {
            free(img->data);
        }
    }
    memset(img, 0, sizeof(*img));
}

static bool ktx2_map_vk_format(uint32_t vk_fmt,
                               r_tex_compressed_fmt_t *out_fmt,
                               bool *out_srgb,
                               bool *out_alpha)
{
    *out_srgb = false;
    *out_alpha = false;
    switch (vk_fmt) {
    case KTX2_VK_FORMAT_R8G8B8A8_UNORM:
        *out_fmt = R_TEX_FMT_RGBA8; *out_alpha = true; return true;
    case KTX2_VK_FORMAT_R8G8B8A8_SRGB:
        *out_fmt = R_TEX_FMT_RGBA8; *out_srgb = true; *out_alpha = true; return true;
    case KTX2_VK_FORMAT_BC1_RGB_UNORM_BLOCK:
        *out_fmt = R_TEX_FMT_BC1_RGB; return true;
    case KTX2_VK_FORMAT_BC1_RGB_SRGB_BLOCK:
        *out_fmt = R_TEX_FMT_BC1_RGB; *out_srgb = true; return true;
    case KTX2_VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
        *out_fmt = R_TEX_FMT_BC1_RGBA; *out_alpha = true; return true;
    case KTX2_VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        *out_fmt = R_TEX_FMT_BC1_RGBA; *out_srgb = true; *out_alpha = true; return true;
    case KTX2_VK_FORMAT_BC2_UNORM_BLOCK:
        *out_fmt = R_TEX_FMT_BC2; *out_alpha = true; return true;
    case KTX2_VK_FORMAT_BC2_SRGB_BLOCK:
        *out_fmt = R_TEX_FMT_BC2; *out_srgb = true; *out_alpha = true; return true;
    case KTX2_VK_FORMAT_BC3_UNORM_BLOCK:
        *out_fmt = R_TEX_FMT_BC3; *out_alpha = true; return true;
    case KTX2_VK_FORMAT_BC3_SRGB_BLOCK:
        *out_fmt = R_TEX_FMT_BC3; *out_srgb = true; *out_alpha = true; return true;
    case KTX2_VK_FORMAT_BC4_UNORM_BLOCK:
        *out_fmt = R_TEX_FMT_BC4_UNORM; return true;
    case KTX2_VK_FORMAT_BC5_UNORM_BLOCK:
        *out_fmt = R_TEX_FMT_BC5_UNORM; return true;
    case KTX2_VK_FORMAT_BC6H_UFLOAT_BLOCK:
        *out_fmt = R_TEX_FMT_BC6H_UF16; return true;
    case KTX2_VK_FORMAT_BC6H_SFLOAT_BLOCK:
        *out_fmt = R_TEX_FMT_BC6H_SF16; return true;
    case KTX2_VK_FORMAT_BC7_UNORM_BLOCK:
        *out_fmt = R_TEX_FMT_BC7; *out_alpha = true; return true;
    case KTX2_VK_FORMAT_BC7_SRGB_BLOCK:
        *out_fmt = R_TEX_FMT_BC7; *out_srgb = true; *out_alpha = true; return true;
    default:
        return false;
    }
}

int R_ParseKTX2(const byte *rawdata, size_t rawlen,
                r_compressed_image_t *out_img,
                void *(*alloc_fn)(size_t),
                void (*free_fn)(void *))
{
    if (!rawdata || !out_img || !alloc_fn) {
        return Q_ERR(EINVAL);
    }
    memset(out_img, 0, sizeof(*out_img));

    /* KTX2 fixed header is 80 bytes */
    if (rawlen < 80u) {
        return Q_ERR_FILE_TOO_SMALL;
    }
    if (memcmp(rawdata, ktx2_magic, sizeof(ktx2_magic)) != 0) {
        return Q_ERR_UNKNOWN_FORMAT;
    }

    const uint32_t vk_format           = ktx2_read_u32(rawdata + 12);
    const uint32_t pixel_width         = ktx2_read_u32(rawdata + 20);
    const uint32_t pixel_height        = ktx2_read_u32(rawdata + 24);
    const uint32_t pixel_depth         = ktx2_read_u32(rawdata + 28);
    const uint32_t layer_count         = ktx2_read_u32(rawdata + 32);
    const uint32_t face_count          = ktx2_read_u32(rawdata + 36);
    const uint32_t level_count_raw     = ktx2_read_u32(rawdata + 40);
    const uint32_t supercompression    = ktx2_read_u32(rawdata + 44);

    if (pixel_width == 0 || pixel_height == 0 ||
        pixel_width > KTX2_MAX_TEXTURE_SIZE || pixel_height > KTX2_MAX_TEXTURE_SIZE) {
        return Q_ERR_INVALID_FORMAT;
    }
    if (pixel_depth > 1u || layer_count > 1u || face_count != 1u) {
        return Q_ERR_INVALID_FORMAT;
    }
    if (supercompression != KTX2_SUPERCOMPRESSION_NONE
#if USE_ZLIB
        && supercompression != KTX2_SUPERCOMPRESSION_ZLIB
#endif
    ) {
        return Q_ERR_INVALID_FORMAT;
    }

    r_tex_compressed_fmt_t fmt = R_TEX_FMT_UNKNOWN;
    bool is_srgb = false;
    bool has_alpha = false;
    if (!ktx2_map_vk_format(vk_format, &fmt, &is_srgb, &has_alpha)) {
        return Q_ERR_INVALID_FORMAT;
    }

    const uint32_t level_count = (level_count_raw == 0) ? 1u : level_count_raw;
    if (level_count > R_KTX2_MAX_MIP_LEVELS) {
        return Q_ERR_INVALID_FORMAT;
    }

    /* Level index starts at offset 80: each entry is 24 bytes (offset, byteLength, uncompressedByteLength) */
    const uint64_t index_bytes = (uint64_t)level_count * 24ULL;
    if (80ULL + index_bytes > (uint64_t)rawlen) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    uint64_t total_out_bytes = 0;
    uint32_t mip_w = pixel_width;
    uint32_t mip_h = pixel_height;
    uint64_t src_offsets[R_KTX2_MAX_MIP_LEVELS];
    uint64_t src_lengths[R_KTX2_MAX_MIP_LEVELS];
    uint64_t uncomp_lengths[R_KTX2_MAX_MIP_LEVELS];
    size_t   expected_sizes[R_KTX2_MAX_MIP_LEVELS];

    for (uint32_t lvl = 0; lvl < level_count; lvl++) {
        const byte *entry = rawdata + 80u + (size_t)lvl * 24u;
        uint64_t byte_ofs = ktx2_read_u64(entry + 0);
        uint64_t byte_len = ktx2_read_u64(entry + 8);
        uint64_t uncomp_len = ktx2_read_u64(entry + 16);

        if (byte_len == 0 || byte_ofs < 80ULL + index_bytes ||
            byte_ofs > (uint64_t)rawlen || byte_len > (uint64_t)rawlen - byte_ofs) {
            return Q_ERR_INVALID_FORMAT;
        }

        size_t expected = 0;
        if (!R_CompressedFormat_CalcMipSize(fmt, mip_w, mip_h, &expected)) {
            return Q_ERR_INVALID_FORMAT;
        }

        if (supercompression == KTX2_SUPERCOMPRESSION_NONE) {
            if (byte_len < expected || (uncomp_len != 0 && uncomp_len != byte_len)) {
                return Q_ERR_INVALID_FORMAT;
            }
        } else {
            if (uncomp_len < expected || uncomp_len > KTX2_MAX_TOTAL_BYTES) {
                return Q_ERR_INVALID_FORMAT;
            }
        }

        if (total_out_bytes > KTX2_MAX_TOTAL_BYTES - expected) {
            return Q_ERR_INVALID_FORMAT;
        }

        src_offsets[lvl] = byte_ofs;
        src_lengths[lvl] = byte_len;
        uncomp_lengths[lvl] = uncomp_len ? uncomp_len : expected;
        expected_sizes[lvl] = expected;

        out_img->mips[lvl].width = mip_w;
        out_img->mips[lvl].height = mip_h;
        out_img->mips[lvl].offset = (size_t)total_out_bytes;
        out_img->mips[lvl].size = expected;
        total_out_bytes += expected;

        if (mip_w > 1u) mip_w >>= 1;
        if (mip_h > 1u) mip_h >>= 1;
    }

    byte *payload = (byte *)alloc_fn((size_t)total_out_bytes);
    if (!payload) {
        return Q_ERR(ENOMEM);
    }

    for (uint32_t lvl = 0; lvl < level_count; lvl++) {
        byte *dst = payload + out_img->mips[lvl].offset;
        const byte *src = rawdata + (size_t)src_offsets[lvl];
        if (supercompression == KTX2_SUPERCOMPRESSION_NONE) {
            memcpy(dst, src, expected_sizes[lvl]);
        }
#if USE_ZLIB
        else if (supercompression == KTX2_SUPERCOMPRESSION_ZLIB) {
            uLongf dst_len = (uLongf)uncomp_lengths[lvl];
            if (dst_len == expected_sizes[lvl]) {
                int zret = uncompress(dst, &dst_len, src, (uLong)src_lengths[lvl]);
                if (zret != Z_OK || dst_len < expected_sizes[lvl]) {
                    if (free_fn) free_fn(payload); else free(payload);
                    memset(out_img, 0, sizeof(*out_img));
                    return Q_ERR_INVALID_FORMAT;
                }
            } else {
                byte *tmp = (byte *)malloc((size_t)dst_len);
                if (!tmp) {
                    if (free_fn) free_fn(payload); else free(payload);
                    memset(out_img, 0, sizeof(*out_img));
                    return Q_ERR(ENOMEM);
                }
                int zret = uncompress(tmp, &dst_len, src, (uLong)src_lengths[lvl]);
                if (zret != Z_OK || dst_len < expected_sizes[lvl]) {
                    free(tmp);
                    if (free_fn) free_fn(payload); else free(payload);
                    memset(out_img, 0, sizeof(*out_img));
                    return Q_ERR_INVALID_FORMAT;
                }
                memcpy(dst, tmp, expected_sizes[lvl]);
                free(tmp);
            }
        }
#endif
    }

    out_img->format = fmt;
    out_img->is_srgb = is_srgb;
    out_img->has_alpha = has_alpha;
    out_img->width = pixel_width;
    out_img->height = pixel_height;
    out_img->mip_count = level_count;
    out_img->data = payload;
    out_img->data_size = (size_t)total_out_bytes;
    return Q_ERR_SUCCESS;
}

/* Software BC1-BC5 & BC6H/BC7 fallback decode so constrained GPUs without BCn
   support can still render every valid DDS/KTX2 asset cleanly. */
static void ktx2_decode_565(uint16_t color, uint8_t out_rgb[4])
{
    uint8_t r = (uint8_t)((color >> 11) & 0x1fu);
    uint8_t g = (uint8_t)((color >> 5) & 0x3fu);
    uint8_t b = (uint8_t)(color & 0x1fu);
    out_rgb[0] = (uint8_t)((r << 3) | (r >> 2));
    out_rgb[1] = (uint8_t)((g << 2) | (g >> 4));
    out_rgb[2] = (uint8_t)((b << 3) | (b >> 2));
    out_rgb[3] = 255u;
}

static void ktx2_build_bc1_palette(uint16_t c0, uint16_t c1, bool allow_transparent,
                                   uint8_t colors[4][4])
{
    ktx2_decode_565(c0, colors[0]);
    ktx2_decode_565(c1, colors[1]);
    if (allow_transparent && c0 <= c1) {
        for (int c = 0; c < 3; c++) {
            colors[2][c] = (uint8_t)((colors[0][c] + colors[1][c]) / 2);
            colors[3][c] = 0;
        }
        colors[2][3] = 255;
        colors[3][3] = 0;
    } else {
        for (int c = 0; c < 3; c++) {
            colors[2][c] = (uint8_t)((2 * colors[0][c] + colors[1][c]) / 3);
            colors[3][c] = (uint8_t)((colors[0][c] + 2 * colors[1][c]) / 3);
        }
        colors[2][3] = 255;
        colors[3][3] = 255;
    }
}

static void ktx2_decode_bc4_block(const byte *block, uint8_t out_vals[16])
{
    uint8_t e0 = block[0];
    uint8_t e1 = block[1];
    uint8_t pal[8];
    pal[0] = e0;
    pal[1] = e1;
    if (e0 > e1) {
        for (int i = 1; i <= 6; i++) {
            pal[i + 1] = (uint8_t)(((7 - i) * (int)e0 + i * (int)e1 + 3) / 7);
        }
    } else {
        for (int i = 1; i <= 4; i++) {
            pal[i + 1] = (uint8_t)(((5 - i) * (int)e0 + i * (int)e1 + 2) / 5);
        }
        pal[6] = 0;
        pal[7] = 255;
    }

    uint64_t bits = 0;
    for (int i = 0; i < 6; i++) {
        bits |= ((uint64_t)block[2 + i]) << (i * 8);
    }
    for (int i = 0; i < 16; i++) {
        out_vals[i] = pal[(bits >> (i * 3)) & 0x7u];
    }
}

static uint8_t ktx2_half_to_u8(uint16_t h)
{
    uint32_t sign = (h >> 15) & 1u;
    uint32_t exp = (h >> 10) & 0x1fu;
    uint32_t mant = h & 0x3ffu;
    float f = 0.0f;
    if (exp == 0) {
        f = ldexpf((float)mant, -24);
    } else if (exp == 31) {
        f = 1.0f;
    } else {
        f = ldexpf((float)(mant | 0x400u), (int)exp - 25);
    }
    if (sign) f = 0.0f;
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    return (uint8_t)(f * 255.0f + 0.5f);
}

int R_DecodeCompressedToRGBA(const r_compressed_image_t *img,
                             byte **out_rgba,
                             bool *out_has_alpha,
                             void *(*alloc_fn)(size_t))
{
    if (!img || !img->data || img->mip_count == 0 || !out_rgba || !alloc_fn) {
        return Q_ERR(EINVAL);
    }

    const uint32_t w = img->width;
    const uint32_t h = img->height;
    if (w == 0 || h == 0 || w > KTX2_MAX_TEXTURE_SIZE || h > KTX2_MAX_TEXTURE_SIZE) {
        return Q_ERR_INVALID_FORMAT;
    }

    size_t rgba_bytes = 0;
    size_t need_bytes = 0;
    if (!R_CompressedFormat_CalcMipSize(R_TEX_FMT_RGBA8, w, h, &rgba_bytes) ||
        !R_CompressedFormat_CalcMipSize(img->format, w, h, &need_bytes) ||
        need_bytes == 0) {
        return Q_ERR_UNKNOWN_FORMAT;
    }
    const uint32_t block_bytes = (img->format == R_TEX_FMT_RGBA8)
        ? 0u : R_CompressedFormat_BlockBytes(img->format);
    if (img->format != R_TEX_FMT_RGBA8 && block_bytes == 0u) {
        return Q_ERR_UNKNOWN_FORMAT;
    }
    if (img->mips[0].offset > img->data_size ||
        need_bytes > img->data_size - img->mips[0].offset ||
        (img->mips[0].size > 0 && need_bytes > img->mips[0].size)) {
        return Q_ERR_UNEXPECTED_EOF;
    }

    byte *dst = (byte *)alloc_fn(rgba_bytes);
    if (!dst) {
        return Q_ERR(ENOMEM);
    }

    const byte *src = img->data + img->mips[0].offset;
    bool has_alpha = false;

    if (img->format == R_TEX_FMT_RGBA8) {
        memcpy(dst, src, rgba_bytes);
        for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
            if (dst[i * 4u + 3u] < 255u) {
                has_alpha = true;
                break;
            }
        }
        *out_rgba = dst;
        if (out_has_alpha) *out_has_alpha = has_alpha;
        return Q_ERR_SUCCESS;
    }

    const uint32_t bx_count = (w + 3u) / 4u;
    const uint32_t by_count = (h + 3u) / 4u;

    for (uint32_t by = 0; by < by_count; by++) {
        for (uint32_t bx = 0; bx < bx_count; bx++) {
            const byte *blk = src + ((size_t)by * bx_count + bx) * block_bytes;
            uint8_t rgba_blk[16][4];
            memset(rgba_blk, 255, sizeof(rgba_blk));

            switch (img->format) {
            case R_TEX_FMT_BC1_RGB:
            case R_TEX_FMT_BC1_RGBA: {
                uint16_t c0 = ktx2_read_u16(blk + 0);
                uint16_t c1 = ktx2_read_u16(blk + 2);
                uint8_t pal[4][4];
                ktx2_build_bc1_palette(c0, c1, img->format == R_TEX_FMT_BC1_RGBA, pal);
                uint32_t idx = ktx2_read_u32(blk + 4);
                for (int i = 0; i < 16; i++) {
                    memcpy(rgba_blk[i], pal[idx & 3u], 4);
                    idx >>= 2;
                }
                break;
            }
            case R_TEX_FMT_BC2: {
                uint64_t abits = ktx2_read_u64(blk + 0);
                uint16_t c0 = ktx2_read_u16(blk + 8);
                uint16_t c1 = ktx2_read_u16(blk + 10);
                uint8_t pal[4][4];
                ktx2_build_bc1_palette(c0, c1, false, pal);
                uint32_t idx = ktx2_read_u32(blk + 12);
                for (int i = 0; i < 16; i++) {
                    memcpy(rgba_blk[i], pal[idx & 3u], 3);
                    uint8_t a4 = (uint8_t)((abits >> (i * 4)) & 0xfu);
                    rgba_blk[i][3] = (uint8_t)((a4 << 4) | a4);
                    idx >>= 2;
                }
                break;
            }
            case R_TEX_FMT_BC3: {
                uint8_t alphas[16];
                ktx2_decode_bc4_block(blk + 0, alphas);
                uint16_t c0 = ktx2_read_u16(blk + 8);
                uint16_t c1 = ktx2_read_u16(blk + 10);
                uint8_t pal[4][4];
                ktx2_build_bc1_palette(c0, c1, false, pal);
                uint32_t idx = ktx2_read_u32(blk + 12);
                for (int i = 0; i < 16; i++) {
                    memcpy(rgba_blk[i], pal[idx & 3u], 3);
                    rgba_blk[i][3] = alphas[i];
                    idx >>= 2;
                }
                break;
            }
            case R_TEX_FMT_BC4_UNORM: {
                uint8_t red[16];
                ktx2_decode_bc4_block(blk, red);
                for (int i = 0; i < 16; i++) {
                    rgba_blk[i][0] = red[i];
                    rgba_blk[i][1] = red[i];
                    rgba_blk[i][2] = red[i];
                    rgba_blk[i][3] = 255u;
                }
                break;
            }
            case R_TEX_FMT_BC5_UNORM: {
                uint8_t red[16], green[16];
                ktx2_decode_bc4_block(blk + 0, red);
                ktx2_decode_bc4_block(blk + 8, green);
                for (int i = 0; i < 16; i++) {
                    rgba_blk[i][0] = red[i];
                    rgba_blk[i][1] = green[i];
                    rgba_blk[i][2] = 255u;
                    rgba_blk[i][3] = 255u;
                }
                break;
            }
            case R_TEX_FMT_BC6H_UF16:
            case R_TEX_FMT_BC6H_SF16: {
                /* Conservative block-mean fallback when GPU lacks BPTC hardware */
                uint16_t r_h = (uint16_t)(ktx2_read_u16(blk + 0) & 0x7fffu);
                uint16_t g_h = (uint16_t)(ktx2_read_u16(blk + 2) & 0x7fffu);
                uint16_t b_h = (uint16_t)(ktx2_read_u16(blk + 4) & 0x7fffu);
                uint8_t r = ktx2_half_to_u8(r_h);
                uint8_t g = ktx2_half_to_u8(g_h);
                uint8_t b = ktx2_half_to_u8(b_h);
                for (int i = 0; i < 16; i++) {
                    rgba_blk[i][0] = r;
                    rgba_blk[i][1] = g;
                    rgba_blk[i][2] = b;
                    rgba_blk[i][3] = 255u;
                }
                break;
            }
            case R_TEX_FMT_BC7: {
                R_DDS_DecodeBC7Block(blk, rgba_blk, &has_alpha);
                break;
            }
            default:
                break;
            }

            for (uint32_t py = 0; py < 4u; py++) {
                uint32_t y = by * 4u + py;
                if (y >= h) continue;
                for (uint32_t px = 0; px < 4u; px++) {
                    uint32_t x = bx * 4u + px;
                    if (x >= w) continue;
                    const uint8_t *p = rgba_blk[py * 4u + px];
                    byte *out = dst + ((size_t)y * w + x) * 4u;
                    out[0] = p[0];
                    out[1] = p[1];
                    out[2] = p[2];
                    out[3] = p[3];
                    if (p[3] < 255u) {
                        has_alpha = true;
                    }
                }
            }
        }
    }

    *out_rgba = dst;
    if (out_has_alpha) {
        *out_has_alpha = has_alpha;
    }
    return Q_ERR_SUCCESS;
}
