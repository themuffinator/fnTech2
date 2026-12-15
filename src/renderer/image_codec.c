/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2003-2006 Andrey Nazarov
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

#include "renderer/image_codec.h"
#include "renderer/dds.h"
#include "renderer/ktx2.h"
#include "common/common.h"
#include "common/error.h"
#include "common/intreadwrite.h"
#include "common/sizebuf.h"
#include "common/zone.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if USE_PNG
#include <png.h>
#endif

#if USE_JPG
#include <jpeglib.h>
#endif

#define CODEC_MAX_DIM 8192

static void *codec_alloc_renderer(size_t size)
{
    return Z_TagMalloc(size, TAG_RENDERER);
}

static bool codec_check_dims(uint32_t w, uint32_t h)
{
    return w >= 1 && h >= 1 && w <= CODEC_MAX_DIM && h <= CODEC_MAX_DIM;
}

static bool codec_scan_has_alpha(const byte *rgba, int w, int h)
{
    size_t count = (size_t)w * (size_t)h;
    for (size_t i = 0; i < count; i++) {
        if (rgba[i * 4 + 3] < 255) {
            return true;
        }
    }
    return false;
}

#if USE_PNG

typedef struct {
    png_const_bytep next_in;
    png_size_t avail_in;
} codec_png_io_t;

typedef struct {
    jmp_buf jmp;
    bool    suppress_last_error;
} codec_png_err_t;

static void codec_png_read_fn(png_structp png_ptr, png_bytep buf, png_size_t size)
{
    codec_png_io_t *io = png_get_io_ptr(png_ptr);
    if (size > io->avail_in) {
        png_error(png_ptr, "unexpected EOF");
        return;
    }
    memcpy(buf, io->next_in, size);
    io->next_in += size;
    io->avail_in -= size;
}

static void codec_png_error_fn(png_structp png_ptr, png_const_charp msg)
{
    codec_png_err_t *err = png_get_error_ptr(png_ptr);
    if (msg && !err->suppress_last_error) {
        Com_SetLastError(msg);
    }
    longjmp(err->jmp, 1);
}

static void codec_png_warn_fn(png_structp png_ptr, png_const_charp msg)
{
    (void)png_ptr;
    (void)msg;
}

static bool codec_png_decode_header(png_structp png_ptr, png_infop info_ptr,
                                    codec_png_io_t *io, int *out_w, int *out_h,
                                    bool *out_opaque)
{
    codec_png_err_t *err = png_get_error_ptr(png_ptr);
    if (setjmp(err->jmp)) {
        return false;
    }

    png_uint_32 w = 0, h = 0;
    int bitdepth = 0, colortype = 0;

    png_set_read_fn(png_ptr, io, codec_png_read_fn);
    png_read_info(png_ptr, info_ptr);

    if (!png_get_IHDR(png_ptr, info_ptr, &w, &h, &bitdepth, &colortype, NULL, NULL, NULL) ||
        !codec_check_dims(w, h)) {
        return false;
    }

    switch (colortype) {
    case PNG_COLOR_TYPE_PALETTE:
        png_set_palette_to_rgb(png_ptr);
        break;
    case PNG_COLOR_TYPE_GRAY:
        if (bitdepth < 8)
            png_set_expand_gray_1_2_4_to_8(png_ptr);
        // fall through
    case PNG_COLOR_TYPE_GRAY_ALPHA:
        png_set_gray_to_rgb(png_ptr);
        break;
    }

    if (bitdepth < 8)
        png_set_packing(png_ptr);
    else if (bitdepth == 16)
        png_set_strip_16(png_ptr);

    png_uint_32 has_trns = png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS);
    if (has_trns)
        png_set_tRNS_to_alpha(png_ptr);

    png_set_filler(png_ptr, 0xff, PNG_FILLER_AFTER);
    png_set_interlace_handling(png_ptr);
    png_read_update_info(png_ptr, info_ptr);

    *out_w = (int)w;
    *out_h = (int)h;
    *out_opaque = !has_trns && !(colortype & PNG_COLOR_MASK_ALPHA);
    return true;
}

static bool codec_png_decode_rows(png_structp png_ptr, png_infop info_ptr, png_bytepp rows)
{
    codec_png_err_t *err = png_get_error_ptr(png_ptr);
    if (setjmp(err->jmp)) {
        return false;
    }
    png_read_image(png_ptr, rows);
    png_read_end(png_ptr, info_ptr);
    return true;
}

static bool codec_decode_png(const byte *data, size_t len,
                             int *out_w, int *out_h, byte **out_rgba, bool *out_has_alpha,
                             void *(*alloc_fn)(size_t), void (*free_fn)(void *),
                             bool suppress_last_error)
{
    if (len < 8 || png_sig_cmp(data, 0, 8) != 0) {
        return false;
    }

    codec_png_err_t err;
    err.suppress_last_error = suppress_last_error;
    png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING,
                                                 &err, codec_png_error_fn, codec_png_warn_fn);
    if (!png_ptr) {
        return false;
    }
    png_set_option(png_ptr, PNG_SKIP_sRGB_CHECK_PROFILE, PNG_OPTION_ON);

    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        png_destroy_read_struct(&png_ptr, NULL, NULL);
        return false;
    }

    codec_png_io_t io = { data, len };
    int w = 0, h = 0;
    bool opaque = true;
    if (!codec_png_decode_header(png_ptr, info_ptr, &io, &w, &h, &opaque)) {
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return false;
    }

    size_t rowbytes = (size_t)w * 4u;
    byte *pixels = alloc_fn(rowbytes * (size_t)h);
    png_bytepp rows = malloc(sizeof(png_bytep) * (size_t)h);
    if (!pixels || !rows) {
        free(rows);
        if (pixels) free_fn(pixels);
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return false;
    }

    for (int y = 0; y < h; y++) {
        rows[y] = pixels + (size_t)y * rowbytes;
    }

    bool ok = codec_png_decode_rows(png_ptr, info_ptr, rows);
    free(rows);
    png_destroy_read_struct(&png_ptr, &info_ptr, NULL);

    if (!ok) {
        free_fn(pixels);
        return false;
    }

    *out_w = w;
    *out_h = h;
    *out_rgba = pixels;
    if (out_has_alpha) {
        *out_has_alpha = opaque ? false : codec_scan_has_alpha(pixels, w, h);
    }
    return true;
}

static bool codec_png_write_rows(png_structp png_ptr, png_infop info_ptr,
                                 FILE *fp, int width, int height,
                                 png_bytepp rows, int compression)
{
    codec_png_err_t *err = png_get_error_ptr(png_ptr);
    if (setjmp(err->jmp)) {
        return false;
    }

    png_init_io(png_ptr, fp);
    png_set_IHDR(png_ptr, info_ptr, (png_uint_32)width, (png_uint_32)height, 8,
                 PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_set_compression_level(png_ptr, Q_clip(compression, 0, 9));
    png_set_rows(png_ptr, info_ptr, rows);
    png_write_png(png_ptr, info_ptr, PNG_TRANSFORM_IDENTITY, NULL);
    return true;
}

bool R_ImageCodec_WritePNG(const char *path, int width, int height,
                           const byte *rgb, int compression)
{
    if (!path || !rgb || !codec_check_dims((uint32_t)width, (uint32_t)height)) {
        return false;
    }

    FILE *fp = fopen(path, "wb");
    if (!fp) {
        return false;
    }

    codec_png_err_t err;
    err.suppress_last_error = false;
    png_structp png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING,
                                                  &err, codec_png_error_fn, codec_png_warn_fn);
    if (!png_ptr) {
        fclose(fp);
        return false;
    }

    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        png_destroy_write_struct(&png_ptr, NULL);
        fclose(fp);
        return false;
    }

    png_bytepp rows = malloc(sizeof(png_bytep) * (size_t)height);
    if (!rows) {
        png_destroy_write_struct(&png_ptr, &info_ptr);
        fclose(fp);
        return false;
    }

    size_t stride = (size_t)width * 3u;
    for (int y = 0; y < height; y++) {
        rows[y] = (png_bytep)(rgb + (size_t)y * stride);
    }

    bool ok = codec_png_write_rows(png_ptr, info_ptr, fp, width, height, rows, compression);
    free(rows);
    png_destroy_write_struct(&png_ptr, &info_ptr);
    if (fclose(fp) != 0) {
        ok = false;
    }
    return ok;
}

#else

bool R_ImageCodec_WritePNG(const char *path, int width, int height,
                           const byte *rgb, int compression)
{
    (void)path; (void)width; (void)height; (void)rgb; (void)compression;
    return false;
}

#endif // USE_PNG

#if USE_JPG

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf jmp;
    bool    suppress_last_error;
} codec_jpg_err_t;

static void codec_jpg_error_exit(j_common_ptr cinfo)
{
    codec_jpg_err_t *jerr = (codec_jpg_err_t *)cinfo->err;
    if (!jerr->suppress_last_error) {
        char buf[JMSG_LENGTH_MAX];
        (*cinfo->err->format_message)(cinfo, buf);
        Com_SetLastError(buf);
    }
    longjmp(jerr->jmp, 1);
}

static void codec_jpg_output_msg(j_common_ptr cinfo)
{
    (void)cinfo;
}

static bool codec_jpg_start(j_decompress_ptr cinfo, const byte *data, size_t len)
{
    codec_jpg_err_t *jerr = (codec_jpg_err_t *)cinfo->err;
    if (setjmp(jerr->jmp)) {
        return false;
    }
    jpeg_create_decompress(cinfo);
    jpeg_mem_src(cinfo, data, (unsigned long)len);
    jpeg_read_header(cinfo, TRUE);
    if (cinfo->out_color_space != JCS_RGB && cinfo->out_color_space != JCS_GRAYSCALE) {
        return false;
    }
    cinfo->out_color_space = JCS_EXT_RGBA;
    jpeg_start_decompress(cinfo);
    if (cinfo->output_components != 4 ||
        !codec_check_dims(cinfo->output_width, cinfo->output_height)) {
        return false;
    }
    return true;
}

static bool codec_jpg_finish(j_decompress_ptr cinfo, JSAMPARRAY rows)
{
    codec_jpg_err_t *jerr = (codec_jpg_err_t *)cinfo->err;
    if (setjmp(jerr->jmp)) {
        return false;
    }
    while (cinfo->output_scanline < cinfo->output_height) {
        jpeg_read_scanlines(cinfo, &rows[cinfo->output_scanline],
                            cinfo->output_height - cinfo->output_scanline);
    }
    jpeg_finish_decompress(cinfo);
    return true;
}

static bool codec_decode_jpg(const byte *data, size_t len,
                             int *out_w, int *out_h, byte **out_rgba, bool *out_has_alpha,
                             void *(*alloc_fn)(size_t), void (*free_fn)(void *),
                             bool suppress_last_error)
{
    if (len < 3 || data[0] != 0xff || data[1] != 0xd8) {
        return false;
    }

    struct jpeg_decompress_struct cinfo;
    codec_jpg_err_t jerr;
    memset(&cinfo, 0, sizeof(cinfo));
    memset(&jerr, 0, sizeof(jerr));
    jerr.suppress_last_error = suppress_last_error;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = codec_jpg_error_exit;
    jerr.pub.output_message = codec_jpg_output_msg;

    if (!codec_jpg_start(&cinfo, data, len)) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    int w = (int)cinfo.output_width;
    int h = (int)cinfo.output_height;
    size_t rowbytes = (size_t)w * 4u;
    byte *pixels = alloc_fn(rowbytes * (size_t)h);
    JSAMPARRAY rows = malloc(sizeof(JSAMPROW) * (size_t)h);
    if (!pixels || !rows) {
        free(rows);
        if (pixels) free_fn(pixels);
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    for (int y = 0; y < h; y++) {
        rows[y] = (JSAMPROW)(pixels + (size_t)y * rowbytes);
    }

    bool ok = codec_jpg_finish(&cinfo, rows);
    free(rows);
    jpeg_destroy_decompress(&cinfo);

    if (!ok) {
        free_fn(pixels);
        return false;
    }

    *out_w = w;
    *out_h = h;
    *out_rgba = pixels;
    if (out_has_alpha) {
        *out_has_alpha = false;
    }
    return true;
}

static bool codec_jpg_compress_rows(j_compress_ptr cinfo, FILE *fp,
                                    int width, int height,
                                    JSAMPARRAY rows, int quality)
{
    codec_jpg_err_t *jerr = (codec_jpg_err_t *)cinfo->err;
    if (setjmp(jerr->jmp)) {
        return false;
    }
    jpeg_create_compress(cinfo);
    jpeg_stdio_dest(cinfo, fp);
    cinfo->image_width = (JDIMENSION)width;
    cinfo->image_height = (JDIMENSION)height;
    cinfo->input_components = 3;
    cinfo->in_color_space = JCS_RGB;
    jpeg_set_defaults(cinfo);
    jpeg_set_quality(cinfo, Q_clip(quality, 1, 100), TRUE);
    jpeg_start_compress(cinfo, TRUE);
    jpeg_write_scanlines(cinfo, rows, (JDIMENSION)height);
    jpeg_finish_compress(cinfo);
    return true;
}

bool R_ImageCodec_WriteJPG(const char *path, int width, int height,
                           const byte *rgb, int quality)
{
    if (!path || !rgb || !codec_check_dims((uint32_t)width, (uint32_t)height)) {
        return false;
    }

    FILE *fp = fopen(path, "wb");
    if (!fp) {
        return false;
    }

    struct jpeg_compress_struct cinfo;
    codec_jpg_err_t jerr;
    memset(&cinfo, 0, sizeof(cinfo));
    memset(&jerr, 0, sizeof(jerr));
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = codec_jpg_error_exit;
    jerr.pub.output_message = codec_jpg_output_msg;

    JSAMPARRAY rows = malloc(sizeof(JSAMPROW) * (size_t)height);
    if (!rows) {
        fclose(fp);
        return false;
    }

    size_t stride = (size_t)width * 3u;
    for (int y = 0; y < height; y++) {
        rows[y] = (JSAMPROW)(rgb + (size_t)y * stride);
    }

    bool ok = codec_jpg_compress_rows(&cinfo, fp, width, height, rows, quality);
    free(rows);
    jpeg_destroy_compress(&cinfo);
    if (fclose(fp) != 0) {
        ok = false;
    }
    return ok;
}

#else

bool R_ImageCodec_WriteJPG(const char *path, int width, int height,
                           const byte *rgb, int quality)
{
    (void)path; (void)width; (void)height; (void)rgb; (void)quality;
    return false;
}

#endif // USE_JPG

// TGA decoder (matches Q2PRO images.c)
enum {
    CODEC_TGA_COLORMAP = 1,
    CODEC_TGA_RGB = 2,
    CODEC_TGA_MONO = 3,
    CODEC_TGA_RLE = 8,
};

#define CODEC_TGA_HEADER_SIZE 18
#define CODEC_TGA_RIGHTTOLEFT 0x10
#define CODEC_TGA_TOPTOBOTTOM 0x20
#define CODEC_TGA_INTERLEAVE_2 0x40
#define CODEC_TGA_INTERLEAVE_4 0x80

static uint32_t codec_tga_unpack(const byte *in, int bpp)
{
    switch (bpp) {
    case 1:
        return COLOR_U32_RGBA(in[0], in[0], in[0], 255);
    case 2: {
        uint16_t v = RL16(in);
        byte r = (byte)(((v >> 10) & 31) * 255 / 31);
        byte g = (byte)(((v >> 5) & 31) * 255 / 31);
        byte b = (byte)((v & 31) * 255 / 31);
        byte a = (v & 0x8000) ? 255 : 0;
        return COLOR_U32_RGBA(r, g, b, a);
    }
    case 3:
        return COLOR_U32_RGBA(in[2], in[1], in[0], 255);
    case 4:
        return COLOR_U32_RGBA(in[2], in[1], in[0], in[3]);
    default:
        return COLOR_U32_BLACK;
    }
}

static bool codec_decode_tga(const byte *rawdata, size_t rawlen,
                             int *out_w, int *out_h, byte **out_rgba, bool *out_has_alpha,
                             void *(*alloc_fn)(size_t), void (*free_fn)(void *))
{
    if (rawlen < CODEC_TGA_HEADER_SIZE) {
        return false;
    }

    sizebuf_t s;
    SZ_InitRead(&s, rawdata, rawlen);

    unsigned id_length = (unsigned)SZ_ReadByte(&s);
    unsigned colormap_type = (unsigned)SZ_ReadByte(&s);
    unsigned image_type = (unsigned)SZ_ReadByte(&s);
    unsigned colormap_start = (unsigned)SZ_ReadWord(&s);
    unsigned colormap_length = (unsigned)SZ_ReadWord(&s);
    unsigned colormap_size = (unsigned)SZ_ReadByte(&s);
    s.readcount += 4;
    unsigned w = (unsigned)SZ_ReadWord(&s);
    unsigned h = (unsigned)SZ_ReadWord(&s);
    unsigned pixel_size = (unsigned)SZ_ReadByte(&s);
    unsigned attributes = (unsigned)SZ_ReadByte(&s);

    bool rle = (image_type & CODEC_TGA_RLE) != 0;
    image_type &= ~CODEC_TGA_RLE;

    if (image_type != CODEC_TGA_COLORMAP && image_type != CODEC_TGA_RGB &&
        image_type != CODEC_TGA_MONO) {
        return false;
    }
    if (!codec_check_dims(w, h)) {
        return false;
    }
    if (pixel_size != 8 && pixel_size != 15 && pixel_size != 16 &&
        pixel_size != 24 && pixel_size != 32) {
        return false;
    }

    int interleave = 1;
    switch (attributes & (CODEC_TGA_INTERLEAVE_2 | CODEC_TGA_INTERLEAVE_4)) {
    case 0: interleave = 1; break;
    case CODEC_TGA_INTERLEAVE_2: interleave = 2; break;
    case CODEC_TGA_INTERLEAVE_4: interleave = 4; break;
    default: return false;
    }

    if (image_type == CODEC_TGA_COLORMAP && (!colormap_type || pixel_size != 8)) {
        return false;
    }

    if (id_length && !SZ_ReadData(&s, id_length)) {
        return false;
    }

    uint32_t colormap[256];
    memset(colormap, 0, sizeof(colormap));
    if (colormap_type) {
        if (colormap_size != 15 && colormap_size != 16 &&
            colormap_size != 24 && colormap_size != 32) {
            return false;
        }
        if (colormap_start + colormap_length > 256) {
            return false;
        }
        int cm_bpp = (int)((colormap_size + 1) / 8);
        const byte *in = SZ_ReadData(&s, colormap_length * (size_t)cm_bpp);
        if (!in) {
            return false;
        }
        if (image_type == CODEC_TGA_COLORMAP) {
            for (unsigned i = 0; i < colormap_length; i++) {
                colormap[colormap_start + i] = codec_tga_unpack(in, cm_bpp);
                in += cm_bpp;
            }
        }
    }

    int stride = (int)w * 4;
    byte *pixels = alloc_fn((size_t)h * (size_t)stride);
    uint32_t **row_pointers = malloc(sizeof(uint32_t *) * (size_t)h);
    if (!pixels || !row_pointers) {
        free(row_pointers);
        if (pixels) free_fn(pixels);
        return false;
    }

    byte *start = pixels;
    if (!(attributes & CODEC_TGA_TOPTOBOTTOM)) {
        start += (size_t)(h - 1) * (size_t)stride;
        stride = -stride;
    }
    for (unsigned i = 0, j = 0; i < h; i++) {
        row_pointers[i] = (uint32_t *)(start + (ptrdiff_t)j * stride);
        j += (unsigned)interleave;
        if (j >= h) {
            j = (j + 1u) & (unsigned)(interleave - 1);
        }
    }

    int bpp = (int)((pixel_size + 1) / 8);
    const uint32_t *pal = (image_type == CODEC_TGA_COLORMAP) ? colormap : NULL;
    bool ok = true;

    if (!rle) {
        for (unsigned y = 0; y < h && ok; y++) {
            const byte *in = SZ_ReadData(&s, (size_t)w * (size_t)bpp);
            if (!in) {
                ok = false;
                break;
            }
            for (unsigned x = 0; x < w; x++) {
                row_pointers[y][x] = pal ? pal[*in] : codec_tga_unpack(in, bpp);
                in += bpp;
            }
        }
    } else {
        unsigned packet_size = 0;
        bool is_rle = false;
        uint32_t rle_color = 0;
        for (unsigned y = 0; y < h && ok; y++) {
            for (unsigned x = 0; x < w && ok; x++) {
                if (!packet_size) {
                    int hdr = SZ_ReadByte(&s);
                    if (hdr < 0) {
                        ok = false;
                        break;
                    }
                    is_rle = (hdr & 0x80) != 0;
                    packet_size = (unsigned)(hdr & 0x7f) + 1u;
                    if (is_rle) {
                        const byte *in = SZ_ReadData(&s, (size_t)bpp);
                        if (!in) {
                            ok = false;
                            break;
                        }
                        rle_color = pal ? pal[*in] : codec_tga_unpack(in, bpp);
                    }
                }
                if (is_rle) {
                    row_pointers[y][x] = rle_color;
                } else {
                    const byte *in = SZ_ReadData(&s, (size_t)bpp);
                    if (!in) {
                        ok = false;
                        break;
                    }
                    row_pointers[y][x] = pal ? pal[*in] : codec_tga_unpack(in, bpp);
                }
                packet_size--;
            }
        }
    }

    if (ok && (attributes & CODEC_TGA_RIGHTTOLEFT)) {
        for (unsigned y = 0; y < h; y++) {
            for (unsigned x = 0; x < w / 2; x++) {
                SWAP(uint32_t, row_pointers[y][x], row_pointers[y][w - x - 1]);
            }
        }
    }

    free(row_pointers);
    if (!ok) {
        free_fn(pixels);
        return false;
    }

    *out_w = (int)w;
    *out_h = (int)h;
    *out_rgba = pixels;
    if (out_has_alpha) {
        /* 24-bit RGB and non-colormapped 8-bit grayscale TGAs always unpack with alpha=255 */
        if ((bpp == 3 || (bpp == 1 && !pal))) {
            *out_has_alpha = false;
        } else {
            *out_has_alpha = codec_scan_has_alpha(pixels, (int)w, (int)h);
        }
    }
    return true;
}

bool R_ImageCodec_WriteTGA(const char *path, int width, int height, const byte *rgb)
{
    if (!path || !rgb || !codec_check_dims((uint32_t)width, (uint32_t)height)) {
        return false;
    }

    FILE *fp = fopen(path, "wb");
    if (!fp) {
        return false;
    }

    byte header[CODEC_TGA_HEADER_SIZE] = { 0 };
    header[2] = 2; // uncompressed true-color
    WL16(&header[12], width);
    WL16(&header[14], height);
    header[16] = 24;
    header[17] = CODEC_TGA_TOPTOBOTTOM;

    bool ok = fwrite(header, sizeof(header), 1, fp) == 1;
    byte *row = malloc((size_t)width * 3u);
    if (!row) {
        ok = false;
    }

    size_t stride = (size_t)width * 3u;
    for (int y = 0; y < height && ok; y++) {
        const byte *src = rgb + (size_t)y * stride;
        byte *dst = row;
        for (int x = 0; x < width; x++, src += 3, dst += 3) {
            dst[0] = src[2];
            dst[1] = src[1];
            dst[2] = src[0];
        }
        if (fwrite(row, stride, 1, fp) != 1) {
            ok = false;
        }
    }

    free(row);
    if (fclose(fp) != 0) {
        ok = false;
    }
    return ok;
}

static bool codec_decode_memory_impl(const byte *data, size_t len, const char *ext_hint,
                                     int *out_w, int *out_h, byte **out_rgba,
                                     bool *out_has_alpha,
                                     void *(*alloc_fn)(size_t), void (*free_fn)(void *),
                                     bool suppress_last_error)
{
    if (!data || !len || !out_w || !out_h || !out_rgba) {
        return false;
    }

    *out_w = 0;
    *out_h = 0;
    *out_rgba = NULL;
    if (out_has_alpha) {
        *out_has_alpha = false;
    }

    // DDS magic ("DDS ")
    if (len >= 4 && data[0] == 'D' && data[1] == 'D' && data[2] == 'S' && data[3] == ' ') {
        bool has_alpha = false;
        if (R_DecodeDDS(data, len, out_w, out_h, out_rgba, &has_alpha, alloc_fn) == Q_ERR_SUCCESS) {
            if (out_has_alpha) {
                *out_has_alpha = has_alpha;
            }
            return true;
        }
        return false;
    }

    // KTX2 magic (0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n')
    static const byte ktx2_magic[12] = {
        0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A
    };
    if (len >= 12 && memcmp(data, ktx2_magic, 12) == 0) {
        r_compressed_image_t cimg;
        memset(&cimg, 0, sizeof(cimg));
        if (R_ParseKTX2(data, len, &cimg, alloc_fn, free_fn) == Q_ERR_SUCCESS) {
            bool has_alpha = false;
            int dec = R_DecodeCompressedToRGBA(&cimg, out_rgba, &has_alpha, alloc_fn);
            int cw = (int)cimg.width;
            int ch = (int)cimg.height;
            R_FreeCompressedImage(&cimg, free_fn);
            if (dec == Q_ERR_SUCCESS && *out_rgba && cw > 0 && ch > 0) {
                *out_w = cw;
                *out_h = ch;
                if (out_has_alpha) {
                    *out_has_alpha = has_alpha;
                }
                return true;
            }
        }
        return false;
    }

#if USE_PNG
    if (len >= 8 && png_sig_cmp(data, 0, 8) == 0) {
        return codec_decode_png(data, len, out_w, out_h, out_rgba, out_has_alpha,
                                alloc_fn, free_fn, suppress_last_error);
    }
#endif

#if USE_JPG
    if (len >= 3 && data[0] == 0xff && data[1] == 0xd8) {
        return codec_decode_jpg(data, len, out_w, out_h, out_rgba, out_has_alpha,
                                alloc_fn, free_fn, suppress_last_error);
    }
#endif

    if (ext_hint && !Q_strcasecmp(ext_hint, ".tga")) {
        return codec_decode_tga(data, len, out_w, out_h, out_rgba, out_has_alpha,
                                alloc_fn, free_fn);
    }

    // Fallback to TGA if magic wasn't DDS/PNG/JPG
    return codec_decode_tga(data, len, out_w, out_h, out_rgba, out_has_alpha,
                            alloc_fn, free_fn);
}

bool R_ImageCodec_DecodeMemory(const byte *data, size_t len, const char *ext_hint,
                               int *out_w, int *out_h, byte **out_rgba,
                               bool *out_has_alpha)
{
    return codec_decode_memory_impl(data, len, ext_hint, out_w, out_h, out_rgba,
                                    out_has_alpha, codec_alloc_renderer, Z_Free, false);
}

bool R_ImageCodec_DecodeMemoryMalloc(const byte *data, size_t len, const char *ext_hint,
                                     int *out_w, int *out_h, byte **out_rgba,
                                     bool *out_has_alpha)
{
    return codec_decode_memory_impl(data, len, ext_hint, out_w, out_h, out_rgba,
                                    out_has_alpha, malloc, free, true);
}
