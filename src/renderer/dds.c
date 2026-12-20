/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "renderer/dds.h"

#include "common/common.h"
#include "common/error.h"
#include "common/intreadwrite.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DDS_MAX_TEXTURE_SIZE 4096

#define DDS_MAGIC 0x20534444u

#define DDS_FOURCC      0x00000004u
#define DDS_RGB         0x00000040u
#define DDS_RGBA        0x00000041u
#define DDS_LUMINANCE   0x00020000u
#define DDS_ALPHA       0x00000002u
#define DDS_ALPHAPIXELS 0x00000001u

#define DDS_CUBEMAP     0x00000200u
#define DDS_FLAGS_VOLUME 0x00200000u

#define DDS_RESOURCE_DIMENSION_TEXTURE2D 3u
#define DDS_RESOURCE_MISC_TEXTURECUBE    0x4u

#define DDS_MAKEFOURCC(ch0, ch1, ch2, ch3) \
    ((uint32_t)(uint8_t)(ch0) | \
    ((uint32_t)(uint8_t)(ch1) << 8) | \
    ((uint32_t)(uint8_t)(ch2) << 16) | \
    ((uint32_t)(uint8_t)(ch3) << 24))

#define DDS_FOURCC_DXT1 DDS_MAKEFOURCC('D', 'X', 'T', '1')
#define DDS_FOURCC_DXT3 DDS_MAKEFOURCC('D', 'X', 'T', '3')
#define DDS_FOURCC_DXT5 DDS_MAKEFOURCC('D', 'X', 'T', '5')
#define DDS_FOURCC_ATI1 DDS_MAKEFOURCC('A', 'T', 'I', '1')
#define DDS_FOURCC_BC4U DDS_MAKEFOURCC('B', 'C', '4', 'U')
#define DDS_FOURCC_BC4S DDS_MAKEFOURCC('B', 'C', '4', 'S')
#define DDS_FOURCC_ATI2 DDS_MAKEFOURCC('A', 'T', 'I', '2')
#define DDS_FOURCC_BC5U DDS_MAKEFOURCC('B', 'C', '5', 'U')
#define DDS_FOURCC_BC5S DDS_MAKEFOURCC('B', 'C', '5', 'S')
#define DDS_FOURCC_DX10 DDS_MAKEFOURCC('D', 'X', '1', '0')

typedef struct {
    uint32_t size;
    uint32_t flags;
    uint32_t fourCC;
    uint32_t RGBBitCount;
    uint32_t RBitMask;
    uint32_t GBitMask;
    uint32_t BBitMask;
    uint32_t ABitMask;
} dds_pixel_format_t;

typedef struct {
    uint32_t magic;
    uint32_t size;
    uint32_t flags;
    uint32_t height;
    uint32_t width;
    uint32_t pitchOrLinearSize;
    uint32_t depth;
    uint32_t mipMapCount;
    uint32_t reserved1[11];
    dds_pixel_format_t ddspf;
    uint32_t caps;
    uint32_t caps2;
    uint32_t caps3;
    uint32_t caps4;
    uint32_t reserved2;
} dds_header_t;

typedef struct {
    uint32_t dxgi_format;
    uint32_t resource_dimension;
    uint32_t misc_flag;
    uint32_t array_size;
    uint32_t misc_flags2;
} dds_header_dxt10_t;

_Static_assert(sizeof(dds_pixel_format_t) == 32, "DDS pixel format size mismatch");
_Static_assert(sizeof(dds_header_t) == 128, "DDS header size mismatch");
_Static_assert(sizeof(dds_header_dxt10_t) == 20, "DDS DX10 header size mismatch");

typedef struct {
    uint32_t bits_per_pixel;
    uint32_t r_mask;
    uint32_t g_mask;
    uint32_t b_mask;
    uint32_t a_mask;
    bool luminance;
    bool alpha_only;
    bool force_opaque_alpha;
} dds_uncompressed_desc_t;

typedef enum {
    DDS_CODEC_NONE = 0,
    DDS_CODEC_UNCOMPRESSED,
    DDS_CODEC_BC1,
    DDS_CODEC_BC2,
    DDS_CODEC_BC3,
    DDS_CODEC_BC4_UNORM,
    DDS_CODEC_BC4_SNORM,
    DDS_CODEC_BC5_UNORM,
    DDS_CODEC_BC5_SNORM,
    DDS_CODEC_BC7
} dds_codec_t;

static uint16_t dds_read_u16(const byte *data)
{
    return (uint16_t)(data[0] | (data[1] << 8));
}

static uint32_t dds_read_u32(const byte *data)
{
    return (uint32_t)data[0] |
           ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static uint32_t dds_mask_for_bits(uint32_t bits)
{
    if (!bits)
        return 0;
    if (bits >= 32)
        return 0xffffffffu;
    return (1u << bits) - 1u;
}

static uint8_t dds_extract_component(uint32_t packed, uint32_t mask)
{
    if (!mask)
        return 0;

    uint32_t shift = 0;
    while (((mask >> shift) & 1u) == 0u)
        shift++;

    uint32_t value = (packed & mask) >> shift;
    uint32_t max_value = mask >> shift;
    if (!max_value)
        return 0;

    return (uint8_t)(((uint64_t)value * 255ull + ((uint64_t)max_value / 2ull)) / (uint64_t)max_value);
}

static void dds_decode_565(uint16_t color, uint8_t out_rgb[4])
{
    uint8_t r = (uint8_t)((color >> 11) & 0x1f);
    uint8_t g = (uint8_t)((color >> 5) & 0x3f);
    uint8_t b = (uint8_t)(color & 0x1f);

    out_rgb[0] = (uint8_t)((r << 3) | (r >> 2));
    out_rgb[1] = (uint8_t)((g << 2) | (g >> 4));
    out_rgb[2] = (uint8_t)((b << 3) | (b >> 2));
    out_rgb[3] = 255;
}

static void dds_build_bc_palette(uint16_t c0, uint16_t c1, bool allow_transparent,
                                 uint8_t colors[4][4])
{
    dds_decode_565(c0, colors[0]);
    dds_decode_565(c1, colors[1]);

    if (allow_transparent && c0 <= c1) {
        colors[2][0] = (uint8_t)((colors[0][0] + colors[1][0]) / 2);
        colors[2][1] = (uint8_t)((colors[0][1] + colors[1][1]) / 2);
        colors[2][2] = (uint8_t)((colors[0][2] + colors[1][2]) / 2);
        colors[2][3] = 255;

        colors[3][0] = 0;
        colors[3][1] = 0;
        colors[3][2] = 0;
        colors[3][3] = 0;
    } else {
        colors[2][0] = (uint8_t)((2 * colors[0][0] + colors[1][0]) / 3);
        colors[2][1] = (uint8_t)((2 * colors[0][1] + colors[1][1]) / 3);
        colors[2][2] = (uint8_t)((2 * colors[0][2] + colors[1][2]) / 3);
        colors[2][3] = 255;

        colors[3][0] = (uint8_t)((colors[0][0] + 2 * colors[1][0]) / 3);
        colors[3][1] = (uint8_t)((colors[0][1] + 2 * colors[1][1]) / 3);
        colors[3][2] = (uint8_t)((colors[0][2] + 2 * colors[1][2]) / 3);
        colors[3][3] = 255;
    }
}

static bool dds_calc_rgba_size(uint32_t width, uint32_t height, size_t *out_size)
{
    uint64_t size = (uint64_t)width * (uint64_t)height * 4u;
    if (size > SIZE_MAX)
        return false;

    *out_size = (size_t)size;
    return true;
}

static bool dds_calc_block_size(uint32_t width, uint32_t height, uint32_t block_bytes, size_t *out_size)
{
    uint64_t blocks_x = ((uint64_t)width + 3u) / 4u;
    uint64_t blocks_y = ((uint64_t)height + 3u) / 4u;
    uint64_t size = blocks_x * blocks_y * block_bytes;
    if (size > SIZE_MAX)
        return false;

    *out_size = (size_t)size;
    return true;
}

static void dds_decode_bc1(const byte *src, uint32_t width, uint32_t height,
                           byte *dst, bool *has_alpha)
{
    uint32_t blocks_x = (width + 3u) / 4u;
    uint32_t blocks_y = (height + 3u) / 4u;

    for (uint32_t by = 0; by < blocks_y; by++) {
        for (uint32_t bx = 0; bx < blocks_x; bx++) {
            const byte *block = src + ((by * blocks_x + bx) * 8u);
            uint16_t c0 = dds_read_u16(block + 0);
            uint16_t c1 = dds_read_u16(block + 2);
            uint8_t colors[4][4];
            dds_build_bc_palette(c0, c1, true, colors);

            uint32_t indices = dds_read_u32(block + 4);
            for (uint32_t py = 0; py < 4; py++) {
                uint32_t y = by * 4u + py;
                for (uint32_t px = 0; px < 4; px++) {
                    uint32_t color_idx = indices & 0x3u;
                    indices >>= 2;

                    uint32_t x = bx * 4u + px;
                    if (x >= width || y >= height)
                        continue;

                    byte *out = dst + (((size_t)y * width + x) * 4u);
                    out[0] = colors[color_idx][0];
                    out[1] = colors[color_idx][1];
                    out[2] = colors[color_idx][2];
                    out[3] = colors[color_idx][3];
                    if (colors[color_idx][3] < 255)
                        *has_alpha = true;
                }
            }
        }
    }
}

static void dds_decode_bc2(const byte *src, uint32_t width, uint32_t height,
                           byte *dst, bool *has_alpha)
{
    uint32_t blocks_x = (width + 3u) / 4u;
    uint32_t blocks_y = (height + 3u) / 4u;

    for (uint32_t by = 0; by < blocks_y; by++) {
        for (uint32_t bx = 0; bx < blocks_x; bx++) {
            const byte *block = src + ((by * blocks_x + bx) * 16u);
            uint8_t alpha_values[16];

            for (uint32_t row = 0; row < 4; row++) {
                uint16_t alpha_row = dds_read_u16(block + row * 2u);
                for (uint32_t col = 0; col < 4; col++) {
                    uint8_t a4 = (uint8_t)((alpha_row >> (col * 4u)) & 0x0fu);
                    alpha_values[row * 4u + col] = (uint8_t)(a4 * 17u);
                }
            }

            const byte *color_block = block + 8;
            uint16_t c0 = dds_read_u16(color_block + 0);
            uint16_t c1 = dds_read_u16(color_block + 2);
            uint8_t colors[4][4];
            dds_build_bc_palette(c0, c1, false, colors);

            uint32_t indices = dds_read_u32(color_block + 4);
            for (uint32_t py = 0; py < 4; py++) {
                uint32_t y = by * 4u + py;
                for (uint32_t px = 0; px < 4; px++) {
                    uint32_t color_idx = indices & 0x3u;
                    indices >>= 2;

                    uint32_t x = bx * 4u + px;
                    if (x >= width || y >= height)
                        continue;

                    uint8_t alpha = alpha_values[py * 4u + px];
                    byte *out = dst + (((size_t)y * width + x) * 4u);
                    out[0] = colors[color_idx][0];
                    out[1] = colors[color_idx][1];
                    out[2] = colors[color_idx][2];
                    out[3] = alpha;
                    if (alpha < 255)
                        *has_alpha = true;
                }
            }
        }
    }
}

static void dds_decode_bc3(const byte *src, uint32_t width, uint32_t height,
                           byte *dst, bool *has_alpha)
{
    uint32_t blocks_x = (width + 3u) / 4u;
    uint32_t blocks_y = (height + 3u) / 4u;

    for (uint32_t by = 0; by < blocks_y; by++) {
        for (uint32_t bx = 0; bx < blocks_x; bx++) {
            const byte *block = src + ((by * blocks_x + bx) * 16u);
            uint8_t alpha_palette[8];
            uint8_t a0 = block[0];
            uint8_t a1 = block[1];
            alpha_palette[0] = a0;
            alpha_palette[1] = a1;

            if (a0 > a1) {
                alpha_palette[2] = (uint8_t)((6u * a0 + 1u * a1 + 3u) / 7u);
                alpha_palette[3] = (uint8_t)((5u * a0 + 2u * a1 + 3u) / 7u);
                alpha_palette[4] = (uint8_t)((4u * a0 + 3u * a1 + 3u) / 7u);
                alpha_palette[5] = (uint8_t)((3u * a0 + 4u * a1 + 3u) / 7u);
                alpha_palette[6] = (uint8_t)((2u * a0 + 5u * a1 + 3u) / 7u);
                alpha_palette[7] = (uint8_t)((1u * a0 + 6u * a1 + 3u) / 7u);
            } else {
                alpha_palette[2] = (uint8_t)((4u * a0 + 1u * a1 + 2u) / 5u);
                alpha_palette[3] = (uint8_t)((3u * a0 + 2u * a1 + 2u) / 5u);
                alpha_palette[4] = (uint8_t)((2u * a0 + 3u * a1 + 2u) / 5u);
                alpha_palette[5] = (uint8_t)((1u * a0 + 4u * a1 + 2u) / 5u);
                alpha_palette[6] = 0;
                alpha_palette[7] = 255;
            }

            uint64_t alpha_indices = 0;
            for (uint32_t i = 0; i < 6; i++)
                alpha_indices |= ((uint64_t)block[2 + i]) << (8u * i);

            const byte *color_block = block + 8;
            uint16_t c0 = dds_read_u16(color_block + 0);
            uint16_t c1 = dds_read_u16(color_block + 2);
            uint8_t colors[4][4];
            dds_build_bc_palette(c0, c1, false, colors);

            uint32_t color_indices = dds_read_u32(color_block + 4);
            for (uint32_t py = 0; py < 4; py++) {
                uint32_t y = by * 4u + py;
                for (uint32_t px = 0; px < 4; px++) {
                    uint32_t color_idx = color_indices & 0x3u;
                    color_indices >>= 2;

                    uint32_t alpha_idx = (uint32_t)(alpha_indices & 0x7u);
                    alpha_indices >>= 3;

                    uint32_t x = bx * 4u + px;
                    if (x >= width || y >= height)
                        continue;

                    uint8_t alpha = alpha_palette[alpha_idx];
                    byte *out = dst + (((size_t)y * width + x) * 4u);
                    out[0] = colors[color_idx][0];
                    out[1] = colors[color_idx][1];
                    out[2] = colors[color_idx][2];
                    out[3] = alpha;
                    if (alpha < 255)
                        *has_alpha = true;
                }
            }
        }
    }
}

static void dds_decode_bc4_block_unorm(const byte *block, uint8_t out_values[16])
{
    uint8_t palette[8];
    uint8_t e0 = block[0];
    uint8_t e1 = block[1];
    palette[0] = e0;
    palette[1] = e1;

    if (e0 > e1) {
        palette[2] = (uint8_t)((6u * e0 + 1u * e1 + 3u) / 7u);
        palette[3] = (uint8_t)((5u * e0 + 2u * e1 + 3u) / 7u);
        palette[4] = (uint8_t)((4u * e0 + 3u * e1 + 3u) / 7u);
        palette[5] = (uint8_t)((3u * e0 + 4u * e1 + 3u) / 7u);
        palette[6] = (uint8_t)((2u * e0 + 5u * e1 + 3u) / 7u);
        palette[7] = (uint8_t)((1u * e0 + 6u * e1 + 3u) / 7u);
    } else {
        palette[2] = (uint8_t)((4u * e0 + 1u * e1 + 2u) / 5u);
        palette[3] = (uint8_t)((3u * e0 + 2u * e1 + 2u) / 5u);
        palette[4] = (uint8_t)((2u * e0 + 3u * e1 + 2u) / 5u);
        palette[5] = (uint8_t)((1u * e0 + 4u * e1 + 2u) / 5u);
        palette[6] = 0;
        palette[7] = 255;
    }

    uint64_t indices = 0;
    for (uint32_t i = 0; i < 6; i++)
        indices |= ((uint64_t)block[2 + i]) << (8u * i);

    for (uint32_t i = 0; i < 16; i++) {
        out_values[i] = palette[indices & 0x7u];
        indices >>= 3;
    }
}

static uint8_t dds_snorm_to_u8(int32_t v)
{
    if (v < -127)
        v = -127;
    if (v > 127)
        v = 127;
    return (uint8_t)(((v + 127) * 255 + 127) / 254);
}

static void dds_decode_bc4_block_snorm(const byte *block, uint8_t out_values[16])
{
    int32_t palette[8];
    int32_t e0 = (int8_t)block[0];
    int32_t e1 = (int8_t)block[1];
    if (e0 == -128)
        e0 = -127;
    if (e1 == -128)
        e1 = -127;
    palette[0] = e0;
    palette[1] = e1;

    if (e0 > e1) {
        palette[2] = (6 * e0 + 1 * e1) / 7;
        palette[3] = (5 * e0 + 2 * e1) / 7;
        palette[4] = (4 * e0 + 3 * e1) / 7;
        palette[5] = (3 * e0 + 4 * e1) / 7;
        palette[6] = (2 * e0 + 5 * e1) / 7;
        palette[7] = (1 * e0 + 6 * e1) / 7;
    } else {
        palette[2] = (4 * e0 + 1 * e1) / 5;
        palette[3] = (3 * e0 + 2 * e1) / 5;
        palette[4] = (2 * e0 + 3 * e1) / 5;
        palette[5] = (1 * e0 + 4 * e1) / 5;
        palette[6] = -127;
        palette[7] = 127;
    }

    uint64_t indices = 0;
    for (uint32_t i = 0; i < 6; i++)
        indices |= ((uint64_t)block[2 + i]) << (8u * i);

    for (uint32_t i = 0; i < 16; i++) {
        out_values[i] = dds_snorm_to_u8(palette[indices & 0x7u]);
        indices >>= 3;
    }
}

static void dds_decode_bc4(const byte *src, uint32_t width, uint32_t height,
                           bool is_signed, byte *dst)
{
    uint32_t blocks_x = (width + 3u) / 4u;
    uint32_t blocks_y = (height + 3u) / 4u;

    for (uint32_t by = 0; by < blocks_y; by++) {
        for (uint32_t bx = 0; bx < blocks_x; bx++) {
            const byte *block = src + ((size_t)(by * blocks_x + bx) * 8u);
            uint8_t vals[16];
            if (is_signed)
                dds_decode_bc4_block_snorm(block, vals);
            else
                dds_decode_bc4_block_unorm(block, vals);

            for (uint32_t py = 0; py < 4; py++) {
                uint32_t y = by * 4u + py;
                if (y >= height)
                    continue;
                for (uint32_t px = 0; px < 4; px++) {
                    uint32_t x = bx * 4u + px;
                    if (x >= width)
                        continue;
                    uint8_t v = vals[py * 4u + px];
                    byte *out = dst + (((size_t)y * width + x) * 4u);
                    out[0] = v;
                    out[1] = v;
                    out[2] = v;
                    out[3] = 255;
                }
            }
        }
    }
}

static void dds_decode_bc5(const byte *src, uint32_t width, uint32_t height,
                           bool is_signed, byte *dst)
{
    uint32_t blocks_x = (width + 3u) / 4u;
    uint32_t blocks_y = (height + 3u) / 4u;

    for (uint32_t by = 0; by < blocks_y; by++) {
        for (uint32_t bx = 0; bx < blocks_x; bx++) {
            const byte *block = src + ((size_t)(by * blocks_x + bx) * 16u);
            uint8_t r_vals[16];
            uint8_t g_vals[16];
            if (is_signed) {
                dds_decode_bc4_block_snorm(block + 0, r_vals);
                dds_decode_bc4_block_snorm(block + 8, g_vals);
            } else {
                dds_decode_bc4_block_unorm(block + 0, r_vals);
                dds_decode_bc4_block_unorm(block + 8, g_vals);
            }

            for (uint32_t py = 0; py < 4; py++) {
                uint32_t y = by * 4u + py;
                if (y >= height)
                    continue;
                for (uint32_t px = 0; px < 4; px++) {
                    uint32_t x = bx * 4u + px;
                    if (x >= width)
                        continue;
                    byte *out = dst + (((size_t)y * width + x) * 4u);
                    out[0] = r_vals[py * 4u + px];
                    out[1] = g_vals[py * 4u + px];
                    out[2] = 0;
                    out[3] = 255;
                }
            }
        }
    }
}

/* BC7 decoder per Khronos Data Format Specification / Direct3D 11 BC7 spec */
static const uint16_t bc7_part2[64] = {
    0xccccu, 0x8888u, 0xeeeeu, 0xecc8u, 0xc880u, 0xfeecu, 0xfec8u, 0xec80u,
    0xc800u, 0xffecu, 0xfe80u, 0xe800u, 0xffe8u, 0xff00u, 0xfff0u, 0xf000u,
    0xf710u, 0x008eu, 0x7100u, 0x08ceu, 0x008cu, 0x7310u, 0x3100u, 0x8cceu,
    0x088cu, 0x3110u, 0x6666u, 0x366cu, 0x17e8u, 0x0ff0u, 0x718eu, 0x399cu,
    0xaaaau, 0xf0f0u, 0x5a5au, 0x33ccu, 0x3c3cu, 0x55aau, 0x9696u, 0xa55au,
    0x73ceu, 0x13c8u, 0x324cu, 0x3bdcu, 0x6996u, 0xc33cu, 0x9966u, 0x0660u,
    0x0272u, 0x04e4u, 0x4e40u, 0x2720u, 0xc936u, 0x936cu, 0x39c6u, 0x639cu,
    0x9336u, 0x9cc6u, 0x817eu, 0xe718u, 0xccf0u, 0x0fccu, 0x7744u, 0xee22u,
};

static const uint32_t bc7_part3[64] = {
    0xaa685050u, 0x6a5a5040u, 0x5a5a4200u, 0x5450a0a8u,
    0xa5a50000u, 0xa0a05050u, 0x5555a0a0u, 0x5a5a5050u,
    0xaa550000u, 0xaa555500u, 0xaaaa5500u, 0x90909090u,
    0x94949494u, 0xa4a4a4a4u, 0xa9a59450u, 0x2a0a4250u,
    0xa5945040u, 0x0a425054u, 0xa5a5a500u, 0x55a0a0a0u,
    0xa8a85454u, 0x6a6a4040u, 0xa4a45000u, 0x1a1a0500u,
    0x0050a4a4u, 0xaaa59090u, 0x14696914u, 0x69691400u,
    0xa08585a0u, 0xaa821414u, 0x50a4a450u, 0x6a5a0200u,
    0xa9a58000u, 0x5090a0a8u, 0xa8a09050u, 0x24242424u,
    0x00aa5500u, 0x24924924u, 0x24499224u, 0x50a50a50u,
    0x500aa550u, 0xaaaa4444u, 0x66660000u, 0xa5a0a5a0u,
    0x50a050a0u, 0x69286928u, 0x44aaaa44u, 0x66666600u,
    0xaa444444u, 0x54a854a8u, 0x95809580u, 0x96969600u,
    0xa85454a8u, 0x80959580u, 0xaa141414u, 0x96960000u,
    0xaaaa1414u, 0xa05050a0u, 0xa0a5a5a0u, 0x96000000u,
    0x40804080u, 0xa9a8a9a8u, 0xaaaaaa44u, 0x2a4a5254u,
};

static const uint8_t bc7_anchor2[64] = {
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
    15,  2,  8,  2,  2,  8,  8, 15,  2,  8,  2,  2,  8,  8,  2,  2,
    15, 15,  6,  8,  2,  8, 15, 15,  2,  8,  2,  2,  2, 15, 15,  6,
     6,  2,  6,  8, 15, 15,  2,  2, 15, 15, 15, 15, 15,  2,  2, 15,
};

static const uint8_t bc7_anchor3_2[64] = {
     3,  3, 15, 15,  8,  3, 15, 15,  8,  8,  6,  6,  6,  5,  3,  3,
     3,  3,  8, 15,  3,  3,  6, 10,  5,  8,  8,  6,  8,  5, 15, 15,
     8, 15,  3,  5,  6, 10,  8, 15, 15,  3, 15,  5, 15, 15, 15, 15,
     3, 15,  5,  5,  5,  8,  5, 10,  5, 10,  8, 13, 15, 12,  3,  3,
};

static const uint8_t bc7_anchor3_3[64] = {
    15,  8,  8,  3, 15, 15,  3,  8, 15, 15, 15, 15, 15, 15, 15,  8,
    15,  8, 15,  3, 15,  8, 15,  8,  3, 15,  6, 10, 15, 15, 10,  8,
    15,  3, 15, 10, 10,  8,  9, 10,  6, 15,  8, 15,  3,  6,  6,  8,
    15,  3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,  3, 15, 15,  8,
};

typedef struct {
    uint8_t num_subsets;
    uint8_t part_bits;
    uint8_t rot_bits;
    uint8_t idx_sel_bits;
    uint8_t color_bits;
    uint8_t alpha_bits;
    uint8_t ep_pbits;
    uint8_t shared_pbits;
    uint8_t idx_bits;
    uint8_t idx2_bits;
} bc7_mode_info_t;

static const bc7_mode_info_t bc7_modes[8] = {
    { 3, 4, 0, 0, 4, 0, 1, 0, 3, 0 }, /* Mode 0 */
    { 2, 6, 0, 0, 6, 0, 0, 1, 3, 0 }, /* Mode 1 */
    { 3, 6, 0, 0, 5, 0, 0, 0, 2, 0 }, /* Mode 2 */
    { 2, 6, 0, 0, 7, 0, 1, 0, 2, 0 }, /* Mode 3 */
    { 1, 0, 2, 1, 5, 6, 0, 0, 2, 3 }, /* Mode 4 */
    { 1, 0, 2, 0, 7, 8, 0, 0, 2, 2 }, /* Mode 5 */
    { 1, 0, 0, 0, 7, 7, 1, 0, 4, 0 }, /* Mode 6 */
    { 2, 6, 0, 0, 5, 5, 1, 0, 2, 0 }, /* Mode 7 */
};

static const uint8_t bc7_weights2[4] = { 0, 21, 43, 64 };
static const uint8_t bc7_weights3[8] = { 0, 9, 18, 27, 37, 46, 55, 64 };
static const uint8_t bc7_weights4[16] = {
    0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64
};

static uint32_t bc7_read_bits(const byte *block, uint32_t *bit_pos, uint32_t count)
{
    uint32_t val = 0;
    uint32_t pos = *bit_pos;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t b = (block[(pos + i) >> 3] >> ((pos + i) & 7u)) & 1u;
        val |= b << i;
    }
    *bit_pos = pos + count;
    return val;
}

static uint8_t bc7_unquantize(uint32_t val, uint32_t bits)
{
    val <<= (8u - bits);
    return (uint8_t)(val | (val >> bits));
}

static uint8_t bc7_interp(uint8_t e0, uint8_t e1, uint32_t idx, uint32_t bits)
{
    uint32_t w;
    if (bits == 2)
        w = bc7_weights2[idx & 3u];
    else if (bits == 3)
        w = bc7_weights3[idx & 7u];
    else
        w = bc7_weights4[idx & 15u];
    return (uint8_t)(((64u - w) * e0 + w * e1 + 32u) >> 6);
}

static void dds_decode_bc7_block(const byte *block, uint8_t out_rgba[16][4], bool *has_alpha)
{
    uint32_t mode = 0;
    while (mode < 8 && ((block[0] >> mode) & 1u) == 0u)
        mode++;

    if (mode >= 8) {
        memset(out_rgba, 0, 16 * 4);
        *has_alpha = true;
        return;
    }

    const bc7_mode_info_t *mi = &bc7_modes[mode];
    uint32_t bit_pos = mode + 1u;

    uint32_t part = mi->part_bits ? bc7_read_bits(block, &bit_pos, mi->part_bits) : 0u;
    uint32_t rot = mi->rot_bits ? bc7_read_bits(block, &bit_pos, mi->rot_bits) : 0u;
    uint32_t idx_sel = mi->idx_sel_bits ? bc7_read_bits(block, &bit_pos, mi->idx_sel_bits) : 0u;

    uint32_t ep[6][4];
    memset(ep, 0, sizeof(ep));
    uint32_t num_ep = (uint32_t)mi->num_subsets * 2u;

    for (uint32_t c = 0; c < 3; c++) {
        for (uint32_t i = 0; i < num_ep; i++)
            ep[i][c] = bc7_read_bits(block, &bit_pos, mi->color_bits);
    }
    if (mi->alpha_bits) {
        for (uint32_t i = 0; i < num_ep; i++)
            ep[i][3] = bc7_read_bits(block, &bit_pos, mi->alpha_bits);
    }

    uint32_t c_bits = mi->color_bits;
    uint32_t a_bits = mi->alpha_bits;
    if (mi->ep_pbits) {
        for (uint32_t i = 0; i < num_ep; i++) {
            uint32_t pb = bc7_read_bits(block, &bit_pos, 1);
            for (uint32_t c = 0; c < 3; c++)
                ep[i][c] = (ep[i][c] << 1) | pb;
            if (a_bits)
                ep[i][3] = (ep[i][3] << 1) | pb;
        }
        c_bits++;
        if (a_bits)
            a_bits++;
    } else if (mi->shared_pbits) {
        for (uint32_t s = 0; s < mi->num_subsets; s++) {
            uint32_t pb = bc7_read_bits(block, &bit_pos, 1);
            for (uint32_t k = 0; k < 2; k++) {
                for (uint32_t c = 0; c < 3; c++)
                    ep[s * 2u + k][c] = (ep[s * 2u + k][c] << 1) | pb;
            }
        }
        c_bits++;
    }

    uint8_t ep8[6][4];
    for (uint32_t i = 0; i < num_ep; i++) {
        for (uint32_t c = 0; c < 3; c++)
            ep8[i][c] = bc7_unquantize(ep[i][c], c_bits);
        ep8[i][3] = a_bits ? bc7_unquantize(ep[i][3], a_bits) : 255u;
    }

    uint8_t subsets[16];
    for (uint32_t i = 0; i < 16; i++) {
        if (mi->num_subsets == 1)
            subsets[i] = 0;
        else if (mi->num_subsets == 2)
            subsets[i] = (uint8_t)((bc7_part2[part] >> i) & 1u);
        else
            subsets[i] = (uint8_t)((bc7_part3[part] >> (i * 2u)) & 3u);
    }

    uint32_t idx1[16];
    uint32_t idx2[16];
    for (uint32_t i = 0; i < 16; i++) {
        bool is_anchor = (i == 0) ||
                         (mi->num_subsets == 2 && i == bc7_anchor2[part]) ||
                         (mi->num_subsets == 3 && (i == bc7_anchor3_2[part] || i == bc7_anchor3_3[part]));
        uint32_t b = is_anchor ? (uint32_t)(mi->idx_bits - 1u) : (uint32_t)mi->idx_bits;
        idx1[i] = bc7_read_bits(block, &bit_pos, b);
    }
    if (mi->idx2_bits) {
        for (uint32_t i = 0; i < 16; i++) {
            uint32_t b = (i == 0) ? (uint32_t)(mi->idx2_bits - 1u) : (uint32_t)mi->idx2_bits;
            idx2[i] = bc7_read_bits(block, &bit_pos, b);
        }
    }

    for (uint32_t i = 0; i < 16; i++) {
        uint32_t s = subsets[i];
        const uint8_t *e0 = ep8[s * 2u + 0u];
        const uint8_t *e1 = ep8[s * 2u + 1u];

        uint32_t ci, cb, ai, ab;
        if (!mi->idx2_bits) {
            ci = ai = idx1[i];
            cb = ab = mi->idx_bits;
        } else if (idx_sel == 0) {
            ci = idx1[i]; cb = mi->idx_bits;
            ai = idx2[i]; ab = mi->idx2_bits;
        } else {
            ci = idx2[i]; cb = mi->idx2_bits;
            ai = idx1[i]; ab = mi->idx_bits;
        }

        uint8_t r = bc7_interp(e0[0], e1[0], ci, cb);
        uint8_t g = bc7_interp(e0[1], e1[1], ci, cb);
        uint8_t b = bc7_interp(e0[2], e1[2], ci, cb);
        uint8_t a = a_bits ? bc7_interp(e0[3], e1[3], ai, ab) : 255u;

        if (rot == 1) {
            uint8_t t = a; a = r; r = t;
        } else if (rot == 2) {
            uint8_t t = a; a = g; g = t;
        } else if (rot == 3) {
            uint8_t t = a; a = b; b = t;
        }

        out_rgba[i][0] = r;
        out_rgba[i][1] = g;
        out_rgba[i][2] = b;
        out_rgba[i][3] = a;
        if (a < 255)
            *has_alpha = true;
    }
}

void R_DDS_DecodeBC7Block(const byte *block, uint8_t out_rgba[16][4], bool *has_alpha)
{
    bool local_alpha = false;
    dds_decode_bc7_block(block, out_rgba, has_alpha ? has_alpha : &local_alpha);
}

static void dds_decode_bc7(const byte *src, uint32_t width, uint32_t height,
                           byte *dst, bool *has_alpha)
{
    uint32_t blocks_x = (width + 3u) / 4u;
    uint32_t blocks_y = (height + 3u) / 4u;

    for (uint32_t by = 0; by < blocks_y; by++) {
        for (uint32_t bx = 0; bx < blocks_x; bx++) {
            const byte *block = src + ((size_t)(by * blocks_x + bx) * 16u);
            uint8_t pixels[16][4];
            bool block_alpha_unused = false;
            dds_decode_bc7_block(block, pixels, &block_alpha_unused);

            for (uint32_t py = 0; py < 4; py++) {
                uint32_t y = by * 4u + py;
                if (y >= height)
                    continue;
                for (uint32_t px = 0; px < 4; px++) {
                    uint32_t x = bx * 4u + px;
                    if (x >= width)
                        continue;
                    const uint8_t *p = pixels[py * 4u + px];
                    byte *out = dst + (((size_t)y * width + x) * 4u);
                    memcpy(out, p, 4);
                    if (p[3] < 255)
                        *has_alpha = true;
                }
            }
        }
    }
}

static int dds_decode_uncompressed(const byte *src, size_t src_len,
                                   uint32_t width, uint32_t height,
                                   const dds_uncompressed_desc_t *desc,
                                   byte **out_rgba, bool *out_has_alpha,
                                   r_dds_alloc_fn alloc_fn)
{
    if (!desc->bits_per_pixel || (desc->bits_per_pixel % 8u) != 0u) {
        Com_SetLastError("DDS: unsupported bits-per-pixel");
        return Q_ERR_INVALID_FORMAT;
    }

    uint32_t bytes_per_pixel = desc->bits_per_pixel / 8u;
    if (bytes_per_pixel == 0u || bytes_per_pixel > 4u) {
        Com_SetLastError("DDS: unsupported pixel stride");
        return Q_ERR_INVALID_FORMAT;
    }

    size_t row_bytes = (((size_t)width * desc->bits_per_pixel) + 7u) / 8u;
    if (row_bytes == 0 || src_len < row_bytes * (size_t)height) {
        Com_SetLastError("DDS: truncated uncompressed pixel data");
        return Q_ERR_FILE_TOO_SMALL;
    }

    size_t rgba_size = 0;
    if (!dds_calc_rgba_size(width, height, &rgba_size)) {
        Com_SetLastError("DDS: image is too large");
        return Q_ERR_INVALID_FORMAT;
    }

    byte *rgba = alloc_fn(rgba_size);
    if (!rgba) {
        Com_SetLastError("DDS: out of memory");
        return Q_ERR(ENOMEM);
    }

    bool has_alpha = false;
    /* Fast path for standard 32-bit RGBA8 / BGRA8 / RGBX8 / BGRX8 */
    if (bytes_per_pixel == 4u && !desc->alpha_only && !desc->luminance) {
        const bool is_rgba = (desc->r_mask == 0x000000ffu && desc->g_mask == 0x0000ff00u &&
                              desc->b_mask == 0x00ff0000u &&
                              (desc->a_mask == 0xff000000u || desc->a_mask == 0u));
        const bool is_bgra = (desc->b_mask == 0x000000ffu && desc->g_mask == 0x0000ff00u &&
                              desc->r_mask == 0x00ff0000u &&
                              (desc->a_mask == 0xff000000u || desc->a_mask == 0u));
        if (is_rgba || is_bgra) {
            const bool force_opaque = desc->force_opaque_alpha || desc->a_mask == 0u;
            for (uint32_t y = 0; y < height; y++) {
                const byte *in = src + row_bytes * (size_t)y;
                byte *out = rgba + ((size_t)y * (size_t)width) * 4u;
                if (is_rgba && !force_opaque) {
                    memcpy(out, in, (size_t)width * 4u);
                    if (!has_alpha) {
                        for (uint32_t x = 0; x < width; x++) {
                            if (out[x * 4u + 3u] < 255) { has_alpha = true; break; }
                        }
                    }
                } else {
                    for (uint32_t x = 0; x < width; x++, in += 4, out += 4) {
                        out[0] = is_bgra ? in[2] : in[0];
                        out[1] = in[1];
                        out[2] = is_bgra ? in[0] : in[2];
                        byte a = force_opaque ? 255 : in[3];
                        out[3] = a;
                        if (a < 255) has_alpha = true;
                    }
                }
            }
            *out_rgba = rgba;
            *out_has_alpha = has_alpha;
            return Q_ERR_SUCCESS;
        }
    }

    for (uint32_t y = 0; y < height; y++) {
        const byte *row = src + row_bytes * (size_t)y;
        for (uint32_t x = 0; x < width; x++) {
            const byte *in = row + x * bytes_per_pixel;
            uint32_t packed = 0;
            for (uint32_t b = 0; b < bytes_per_pixel; b++)
                packed |= ((uint32_t)in[b]) << (8u * b);

            uint8_t r, g, b, a;
            if (desc->alpha_only) {
                uint32_t alpha_mask = desc->a_mask ? desc->a_mask : dds_mask_for_bits(desc->bits_per_pixel);
                a = dds_extract_component(packed, alpha_mask);
                r = g = b = 255;
            } else if (desc->luminance) {
                uint32_t lum_mask = desc->r_mask ? desc->r_mask : dds_mask_for_bits(desc->bits_per_pixel);
                uint8_t lum = dds_extract_component(packed, lum_mask);
                r = g = b = lum;
                a = desc->a_mask ? dds_extract_component(packed, desc->a_mask) : 255;
            } else {
                r = dds_extract_component(packed, desc->r_mask);
                g = dds_extract_component(packed, desc->g_mask);
                b = dds_extract_component(packed, desc->b_mask);
                a = desc->a_mask ? dds_extract_component(packed, desc->a_mask) : 255;
            }

            if (desc->force_opaque_alpha)
                a = 255;

            if (a < 255)
                has_alpha = true;

            byte *out = rgba + (((size_t)y * width + x) * 4u);
            out[0] = r;
            out[1] = g;
            out[2] = b;
            out[3] = a;
        }
    }

    *out_rgba = rgba;
    *out_has_alpha = has_alpha;
    return Q_ERR_SUCCESS;
}

static bool dds_validate_dimensions(uint32_t width, uint32_t height)
{
    return width >= 1 &&
           height >= 1 &&
           width <= DDS_MAX_TEXTURE_SIZE &&
           height <= DDS_MAX_TEXTURE_SIZE;
}

static bool dds_bc1_has_transparent_blocks(const byte *src, uint32_t width, uint32_t height)
{
    uint32_t blocks_x = (width + 3u) / 4u;
    uint32_t blocks_y = (height + 3u) / 4u;
    size_t count = (size_t)blocks_x * (size_t)blocks_y;
    for (size_t i = 0; i < count; i++) {
        const byte *block = src + i * 8u;
        uint16_t c0 = dds_read_u16(block + 0);
        uint16_t c1 = dds_read_u16(block + 2);
        if (c0 <= c1) {
            uint32_t indices = dds_read_u32(block + 4);
            for (int p = 0; p < 16; p++) {
                if ((indices & 3u) == 3u) {
                    return true;
                }
                indices >>= 2;
            }
        }
    }
    return false;
}

int R_ParseDDS(const byte *rawdata, size_t rawlen,
               r_compressed_image_t *out_img,
               r_dds_alloc_fn alloc_fn,
               void (*free_fn)(void *))
{
    if (!rawdata || !out_img || !alloc_fn) {
        return Q_ERR_INVALID_FORMAT;
    }
    memset(out_img, 0, sizeof(*out_img));

    if (rawlen < sizeof(dds_header_t)) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    dds_header_t header;
    memcpy(&header, rawdata, sizeof(header));

    uint32_t magic = LittleLong(header.magic);
    uint32_t header_size = LittleLong(header.size);
    uint32_t width = LittleLong(header.width);
    uint32_t height = LittleLong(header.height);
    uint32_t depth = LittleLong(header.depth);
    uint32_t mip_count = LittleLong(header.mipMapCount);
    uint32_t caps2 = LittleLong(header.caps2);
    uint32_t pf_size = LittleLong(header.ddspf.size);
    uint32_t pf_flags = LittleLong(header.ddspf.flags);
    uint32_t pf_fourcc = LittleLong(header.ddspf.fourCC);

    if (magic != DDS_MAGIC) {
        return Q_ERR_UNKNOWN_FORMAT;
    }
    if (header_size != 124u || pf_size != 32u || !dds_validate_dimensions(width, height)) {
        return Q_ERR_INVALID_FORMAT;
    }
    if ((caps2 & DDS_CUBEMAP) || (caps2 & DDS_FLAGS_VOLUME) || depth > 1u) {
        return Q_ERR_INVALID_FORMAT;
    }

    size_t data_offset = sizeof(dds_header_t);
    r_tex_compressed_fmt_t fmt = R_TEX_FMT_UNKNOWN;
    bool is_srgb = false;
    bool has_alpha = false;

    if ((pf_flags & DDS_FOURCC) && pf_fourcc == DDS_FOURCC_DX10) {
        if (rawlen < data_offset + sizeof(dds_header_dxt10_t)) {
            return Q_ERR_FILE_TOO_SMALL;
        }
        dds_header_dxt10_t dx10;
        memcpy(&dx10, rawdata + data_offset, sizeof(dx10));
        data_offset += sizeof(dds_header_dxt10_t);

        uint32_t dxgi = LittleLong(dx10.dxgi_format);
        uint32_t dim = LittleLong(dx10.resource_dimension);
        uint32_t misc = LittleLong(dx10.misc_flag);
        uint32_t arr = LittleLong(dx10.array_size);
        if (dim != DDS_RESOURCE_DIMENSION_TEXTURE2D || arr != 1u ||
            (misc & DDS_RESOURCE_MISC_TEXTURECUBE)) {
            return Q_ERR_INVALID_FORMAT;
        }
        switch (dxgi) {
        case 71: fmt = R_TEX_FMT_BC1_RGBA; is_srgb = false; break;
        case 72: fmt = R_TEX_FMT_BC1_RGBA; is_srgb = true;  break;
        case 74: fmt = R_TEX_FMT_BC2;      is_srgb = false; has_alpha = true; break;
        case 75: fmt = R_TEX_FMT_BC2;      is_srgb = true;  has_alpha = true; break;
        case 77: fmt = R_TEX_FMT_BC3;      is_srgb = false; has_alpha = true; break;
        case 78: fmt = R_TEX_FMT_BC3;      is_srgb = true;  has_alpha = true; break;
        case 80: fmt = R_TEX_FMT_BC4_UNORM; is_srgb = false; break;
        case 83: fmt = R_TEX_FMT_BC5_UNORM; is_srgb = false; break;
        case 95: fmt = R_TEX_FMT_BC6H_UF16; is_srgb = false; break;
        case 96: fmt = R_TEX_FMT_BC6H_SF16; is_srgb = false; break;
        case 98: fmt = R_TEX_FMT_BC7;      is_srgb = false; has_alpha = true; break;
        case 99: fmt = R_TEX_FMT_BC7;      is_srgb = true;  has_alpha = true; break;
        default:
            return Q_ERR_UNKNOWN_FORMAT;
        }
    } else if (pf_flags & DDS_FOURCC) {
        switch (pf_fourcc) {
        case DDS_FOURCC_DXT1: fmt = R_TEX_FMT_BC1_RGBA; break;
        case DDS_FOURCC_DXT3: fmt = R_TEX_FMT_BC2; has_alpha = true; break;
        case DDS_FOURCC_DXT5: fmt = R_TEX_FMT_BC3; has_alpha = true; break;
        case DDS_FOURCC_ATI1:
        case DDS_FOURCC_BC4U: fmt = R_TEX_FMT_BC4_UNORM; break;
        case DDS_FOURCC_ATI2:
        case DDS_FOURCC_BC5U: fmt = R_TEX_FMT_BC5_UNORM; break;
        default:
            return Q_ERR_UNKNOWN_FORMAT;
        }
    } else {
        return Q_ERR_UNKNOWN_FORMAT;
    }

    if (data_offset >= rawlen) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    const byte *src = rawdata + data_offset;
    size_t avail = rawlen - data_offset;

    if (mip_count == 0u) {
        mip_count = 1u;
    }
    if (mip_count > R_KTX2_MAX_MIP_LEVELS) {
        mip_count = R_KTX2_MAX_MIP_LEVELS;
    }

    size_t total_bytes = 0;
    uint32_t valid_mips = 0;
    uint32_t mw = width;
    uint32_t mh = height;

    for (uint32_t l = 0; l < mip_count; l++) {
        size_t msize = 0;
        if (!R_CompressedFormat_CalcMipSize(fmt, mw, mh, &msize)) {
            return Q_ERR_INVALID_FORMAT;
        }
        if (total_bytes > avail || msize > avail - total_bytes) {
            if (l == 0) {
                return Q_ERR_FILE_TOO_SMALL;
            }
            break;
        }
        out_img->mips[l].width = mw;
        out_img->mips[l].height = mh;
        out_img->mips[l].offset = total_bytes;
        out_img->mips[l].size = msize;
        total_bytes += msize;
        valid_mips++;
        if (mw == 1u && mh == 1u) {
            break;
        }
        mw = (mw > 1u) ? (mw >> 1) : 1u;
        mh = (mh > 1u) ? (mh >> 1) : 1u;
    }

    if (valid_mips == 0u || total_bytes == 0u) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    if (fmt == R_TEX_FMT_BC1_RGBA) {
        has_alpha = false;
        for (uint32_t l = 0; l < valid_mips && !has_alpha; l++) {
            has_alpha = dds_bc1_has_transparent_blocks(
                src + out_img->mips[l].offset,
                out_img->mips[l].width, out_img->mips[l].height);
        }
        if (!has_alpha) {
            fmt = R_TEX_FMT_BC1_RGB;
        }
    }

    byte *buf = (byte *)alloc_fn(total_bytes);
    if (!buf) {
        return Q_ERR(ENOMEM);
    }
    memcpy(buf, src, total_bytes);

    out_img->format = fmt;
    out_img->is_srgb = is_srgb;
    out_img->has_alpha = has_alpha;
    out_img->width = width;
    out_img->height = height;
    out_img->mip_count = valid_mips;
    out_img->data = buf;
    out_img->data_size = total_bytes;
    (void)free_fn;
    return Q_ERR_SUCCESS;
}

int R_DecodeDDS(const byte *rawdata, size_t rawlen,
                int *out_width, int *out_height,
                byte **out_rgba, bool *out_has_alpha,
                r_dds_alloc_fn alloc_fn)
{
    if (!rawdata || !rawlen || !out_width || !out_height || !out_rgba || !out_has_alpha || !alloc_fn)
        return Q_ERR(EINVAL);

    *out_width = 0;
    *out_height = 0;
    *out_rgba = NULL;
    *out_has_alpha = false;

    /* Handle BC6H via shared R_ParseDDS + software decoder fallback (BC1-BC5/BC7 are decoded natively below).
     * Peek the 148-byte DX10 header directly so non-BC6H files skip redundant parse/alloc/copy/free. */
    if (rawlen >= sizeof(dds_header_t) + sizeof(dds_header_dxt10_t)) {
        dds_header_t peek_hdr;
        memcpy(&peek_hdr, rawdata, sizeof(peek_hdr));
        if (LittleLong(peek_hdr.magic) == DDS_MAGIC &&
            (LittleLong(peek_hdr.ddspf.flags) & DDS_FOURCC) &&
            LittleLong(peek_hdr.ddspf.fourCC) == DDS_FOURCC_DX10) {
            dds_header_dxt10_t peek_dx10;
            memcpy(&peek_dx10, rawdata + sizeof(dds_header_t), sizeof(peek_dx10));
            uint32_t dxgi = LittleLong(peek_dx10.dxgi_format);
            if (dxgi == 95u || dxgi == 96u) { /* DXGI_FORMAT_BC6H_UF16 / SF16 */
                r_compressed_image_t parsed;
                int pret = R_ParseDDS(rawdata, rawlen, &parsed, malloc, free);
                if (pret != Q_ERR_SUCCESS) {
                    Com_SetLastError("DDS: failed to parse BC6H image");
                    return pret;
                }
                if (parsed.format == R_TEX_FMT_BC6H_UF16 || parsed.format == R_TEX_FMT_BC6H_SF16) {
                    bool has_alpha = parsed.has_alpha;
                    int dret = R_DecodeCompressedToRGBA(&parsed, out_rgba, &has_alpha, alloc_fn);
                    if (dret == Q_ERR_SUCCESS) {
                        *out_width = (int)parsed.width;
                        *out_height = (int)parsed.height;
                        *out_has_alpha = has_alpha;
                    }
                    R_FreeCompressedImage(&parsed, free);
                    return dret;
                }
                R_FreeCompressedImage(&parsed, free);
                return Q_ERR_INVALID_FORMAT;
            }
        }
    }

    if (rawlen < sizeof(dds_header_t)) {
        Com_SetLastError("DDS: file too small");
        return Q_ERR_FILE_TOO_SMALL;
    }

    dds_header_t header;
    memcpy(&header, rawdata, sizeof(header));

    uint32_t magic = LittleLong(header.magic);
    uint32_t header_size = LittleLong(header.size);
    uint32_t width = LittleLong(header.width);
    uint32_t height = LittleLong(header.height);
    uint32_t depth = LittleLong(header.depth);
    uint32_t caps2 = LittleLong(header.caps2);

    uint32_t pf_size = LittleLong(header.ddspf.size);
    uint32_t pf_flags = LittleLong(header.ddspf.flags);
    uint32_t pf_fourcc = LittleLong(header.ddspf.fourCC);
    uint32_t pf_rgb_bits = LittleLong(header.ddspf.RGBBitCount);
    uint32_t pf_r_mask = LittleLong(header.ddspf.RBitMask);
    uint32_t pf_g_mask = LittleLong(header.ddspf.GBitMask);
    uint32_t pf_b_mask = LittleLong(header.ddspf.BBitMask);
    uint32_t pf_a_mask = LittleLong(header.ddspf.ABitMask);

    if (magic != DDS_MAGIC)
        return Q_ERR_UNKNOWN_FORMAT;

    if (header_size != 124u || pf_size != 32u) {
        Com_SetLastError("DDS: malformed header");
        return Q_ERR_INVALID_FORMAT;
    }

    if (!dds_validate_dimensions(width, height)) {
        Com_SetLastError("DDS: invalid image dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    if ((caps2 & DDS_CUBEMAP) || (caps2 & DDS_FLAGS_VOLUME) || depth > 1u) {
        Com_SetLastError("DDS: cubemap and volume textures are not supported");
        return Q_ERR_INVALID_FORMAT;
    }

    dds_codec_t codec = DDS_CODEC_NONE;
    dds_uncompressed_desc_t uncompressed = { 0 };
    size_t data_offset = sizeof(dds_header_t);

    if ((pf_flags & DDS_FOURCC) && pf_fourcc == DDS_FOURCC_DX10) {
        if (rawlen < data_offset + sizeof(dds_header_dxt10_t)) {
            Com_SetLastError("DDS: truncated DX10 header");
            return Q_ERR_FILE_TOO_SMALL;
        }

        dds_header_dxt10_t dx10;
        memcpy(&dx10, rawdata + data_offset, sizeof(dx10));
        uint32_t dxgi_format = LittleLong(dx10.dxgi_format);
        uint32_t resource_dimension = LittleLong(dx10.resource_dimension);
        uint32_t misc_flag = LittleLong(dx10.misc_flag);
        uint32_t array_size = LittleLong(dx10.array_size);

        data_offset += sizeof(dds_header_dxt10_t);

        if (resource_dimension != DDS_RESOURCE_DIMENSION_TEXTURE2D) {
            Com_SetLastError("DDS: only 2D DX10 textures are supported");
            return Q_ERR_INVALID_FORMAT;
        }

        if (array_size != 1u || (misc_flag & DDS_RESOURCE_MISC_TEXTURECUBE)) {
            Com_SetLastError("DDS: texture arrays and cubemaps are not supported");
            return Q_ERR_INVALID_FORMAT;
        }

        switch (dxgi_format) {
        case 28: // DXGI_FORMAT_R8G8B8A8_UNORM
        case 29: // DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
            codec = DDS_CODEC_UNCOMPRESSED;
            uncompressed.bits_per_pixel = 32;
            uncompressed.r_mask = 0x000000ffu;
            uncompressed.g_mask = 0x0000ff00u;
            uncompressed.b_mask = 0x00ff0000u;
            uncompressed.a_mask = 0xff000000u;
            break;
        case 87: // DXGI_FORMAT_B8G8R8A8_UNORM
        case 91: // DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
            codec = DDS_CODEC_UNCOMPRESSED;
            uncompressed.bits_per_pixel = 32;
            uncompressed.r_mask = 0x00ff0000u;
            uncompressed.g_mask = 0x0000ff00u;
            uncompressed.b_mask = 0x000000ffu;
            uncompressed.a_mask = 0xff000000u;
            break;
        case 88: // DXGI_FORMAT_B8G8R8X8_UNORM
        case 93: // DXGI_FORMAT_B8G8R8X8_UNORM_SRGB
            codec = DDS_CODEC_UNCOMPRESSED;
            uncompressed.bits_per_pixel = 32;
            uncompressed.r_mask = 0x00ff0000u;
            uncompressed.g_mask = 0x0000ff00u;
            uncompressed.b_mask = 0x000000ffu;
            uncompressed.a_mask = 0;
            uncompressed.force_opaque_alpha = true;
            break;
        case 71: // DXGI_FORMAT_BC1_UNORM
        case 72: // DXGI_FORMAT_BC1_UNORM_SRGB
            codec = DDS_CODEC_BC1;
            break;
        case 74: // DXGI_FORMAT_BC2_UNORM
        case 75: // DXGI_FORMAT_BC2_UNORM_SRGB
            codec = DDS_CODEC_BC2;
            break;
        case 77: // DXGI_FORMAT_BC3_UNORM
        case 78: // DXGI_FORMAT_BC3_UNORM_SRGB
            codec = DDS_CODEC_BC3;
            break;
        case 80: // DXGI_FORMAT_BC4_UNORM
            codec = DDS_CODEC_BC4_UNORM;
            break;
        case 81: // DXGI_FORMAT_BC4_SNORM
            codec = DDS_CODEC_BC4_SNORM;
            break;
        case 83: // DXGI_FORMAT_BC5_UNORM
            codec = DDS_CODEC_BC5_UNORM;
            break;
        case 84: // DXGI_FORMAT_BC5_SNORM
            codec = DDS_CODEC_BC5_SNORM;
            break;
        case 98: // DXGI_FORMAT_BC7_UNORM
        case 99: // DXGI_FORMAT_BC7_UNORM_SRGB
            codec = DDS_CODEC_BC7;
            break;
        default:
            Com_SetLastError("DDS: unsupported DX10 format");
            return Q_ERR_INVALID_FORMAT;
        }
    } else if (pf_flags & DDS_FOURCC) {
        switch (pf_fourcc) {
        case DDS_FOURCC_DXT1:
            codec = DDS_CODEC_BC1;
            break;
        case DDS_FOURCC_DXT3:
            codec = DDS_CODEC_BC2;
            break;
        case DDS_FOURCC_DXT5:
            codec = DDS_CODEC_BC3;
            break;
        case DDS_FOURCC_ATI1:
        case DDS_FOURCC_BC4U:
            codec = DDS_CODEC_BC4_UNORM;
            break;
        case DDS_FOURCC_BC4S:
            codec = DDS_CODEC_BC4_SNORM;
            break;
        case DDS_FOURCC_ATI2:
        case DDS_FOURCC_BC5U:
            codec = DDS_CODEC_BC5_UNORM;
            break;
        case DDS_FOURCC_BC5S:
            codec = DDS_CODEC_BC5_SNORM;
            break;
        default:
            Com_SetLastError("DDS: unsupported FOURCC compression");
            return Q_ERR_INVALID_FORMAT;
        }
    } else if (pf_flags & (DDS_RGB | DDS_LUMINANCE | DDS_ALPHA)) {
        codec = DDS_CODEC_UNCOMPRESSED;
        uncompressed.bits_per_pixel = pf_rgb_bits;
        uncompressed.r_mask = pf_r_mask;
        uncompressed.g_mask = pf_g_mask;
        uncompressed.b_mask = pf_b_mask;
        uncompressed.a_mask = pf_a_mask;
        uncompressed.luminance = (pf_flags & DDS_LUMINANCE) != 0;
        uncompressed.alpha_only = (pf_flags & DDS_ALPHA) && !(pf_flags & (DDS_RGB | DDS_LUMINANCE));

        if (uncompressed.alpha_only && !uncompressed.a_mask)
            uncompressed.a_mask = dds_mask_for_bits(uncompressed.bits_per_pixel);

        if (!uncompressed.luminance && !uncompressed.alpha_only &&
            !uncompressed.r_mask && !uncompressed.g_mask && !uncompressed.b_mask) {
            Com_SetLastError("DDS: missing RGB channel masks");
            return Q_ERR_INVALID_FORMAT;
        }

        if (!uncompressed.alpha_only && !(pf_flags & DDS_ALPHAPIXELS))
            uncompressed.a_mask = 0;
    } else {
        Com_SetLastError("DDS: unsupported pixel format");
        return Q_ERR_INVALID_FORMAT;
    }

    if (data_offset >= rawlen) {
        Com_SetLastError("DDS: missing pixel data");
        return Q_ERR_FILE_TOO_SMALL;
    }

    const byte *pixel_data = rawdata + data_offset;
    size_t pixel_len = rawlen - data_offset;

    if (codec == DDS_CODEC_UNCOMPRESSED) {
        int ret = dds_decode_uncompressed(pixel_data, pixel_len,
                                          width, height, &uncompressed,
                                          out_rgba, out_has_alpha, alloc_fn);
        if (ret < 0)
            return ret;
    } else {
        size_t needed = 0;
        uint32_t block_bytes = (codec == DDS_CODEC_BC1 ||
                                codec == DDS_CODEC_BC4_UNORM ||
                                codec == DDS_CODEC_BC4_SNORM) ? 8u : 16u;
        if (!dds_calc_block_size(width, height, block_bytes, &needed)) {
            Com_SetLastError("DDS: compressed texture size overflow");
            return Q_ERR_INVALID_FORMAT;
        }

        if (pixel_len < needed) {
            Com_SetLastError("DDS: truncated compressed pixel data");
            return Q_ERR_FILE_TOO_SMALL;
        }

        size_t rgba_size = 0;
        if (!dds_calc_rgba_size(width, height, &rgba_size)) {
            Com_SetLastError("DDS: image is too large");
            return Q_ERR_INVALID_FORMAT;
        }

        byte *rgba = alloc_fn(rgba_size);
        if (!rgba) {
            Com_SetLastError("DDS: out of memory");
            return Q_ERR(ENOMEM);
        }

        bool has_alpha = false;
        switch (codec) {
        case DDS_CODEC_BC1:
            dds_decode_bc1(pixel_data, width, height, rgba, &has_alpha);
            break;
        case DDS_CODEC_BC2:
            dds_decode_bc2(pixel_data, width, height, rgba, &has_alpha);
            break;
        case DDS_CODEC_BC3:
            dds_decode_bc3(pixel_data, width, height, rgba, &has_alpha);
            break;
        case DDS_CODEC_BC4_UNORM:
            dds_decode_bc4(pixel_data, width, height, false, rgba);
            break;
        case DDS_CODEC_BC4_SNORM:
            dds_decode_bc4(pixel_data, width, height, true, rgba);
            break;
        case DDS_CODEC_BC5_UNORM:
            dds_decode_bc5(pixel_data, width, height, false, rgba);
            break;
        case DDS_CODEC_BC5_SNORM:
            dds_decode_bc5(pixel_data, width, height, true, rgba);
            break;
        case DDS_CODEC_BC7:
            dds_decode_bc7(pixel_data, width, height, rgba, &has_alpha);
            break;
        default:
            Q_assert(!"Unexpected DDS codec");
            break;
        }

        *out_rgba = rgba;
        *out_has_alpha = has_alpha;
    }

    *out_width = (int)width;
    *out_height = (int)height;
    return Q_ERR_SUCCESS;
}

