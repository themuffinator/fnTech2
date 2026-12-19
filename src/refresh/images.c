/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2003-2008 Andrey Nazarov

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

//
// images.c -- image reading and writing functions
//

#include "shared/shared.h"
#include "common/async.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/fs_index.h"
#include "common/storage.h"
#include "common/game_profile.h"
#include <time.h>
#include "common/intreadwrite.h"
#include "common/jobs.h"
#include "common/sizebuf.h"
#include "renderer/asset_residency.h"
#include "renderer/enhanced_fx.h"
#include "system/system.h"
#include "format/heretic2.h"
#include "format/daikatana.h"
#include "format/pcx.h"
#include "format/sin.h"
#include "format/skm.h"
#include "format/sof.h"
#include "format/wal.h"
#include "format/anachronox.h"
#include "q1/q1_wad.h"
#include "images.h"
#include "renderer/hdr_output.h"
#include "renderer/hw_caps.h"
#include "renderer/cvar_sync.h"
#include "renderer/material.h"

extern void GL_PBR_EnsureImage(image_t *image, const byte *opt_diffuse_rgba,
                               int opt_w, int opt_h,
                               surfflags_t surf_flags, int step_id);
extern void MOD_EvictUnusedReferencingImage(const image_t *img);
#include "renderer/dds.h"
#include "renderer/image_codec.h"
#include "renderer/ktx2.h"
#include "renderer/load_profiler.h"
#include "renderer/renderer_backend.h"
#include "renderer/tex_lru.h"

#if USE_PNG
#define PNG_SKIP_SETJMP_CHECK
#include <png.h>
#endif // USE_PNG

#if USE_JPG
#include <jpeglib.h>
#endif

#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include <setjmp.h>

#define R_COLORMAP_PCX    "pics/colormap.pcx"

#define IMG_LOAD(x) \
    static int IMG_Load##x(const byte *rawdata, size_t rawlen, \
        image_t *image, byte **pic)

#define USE_DDS 1

static bool check_image_size(unsigned w, unsigned h)
{
    return (w < 1 || h < 1 || w > MAX_TEXTURE_SIZE || h > MAX_TEXTURE_SIZE);
}

static void *img_alloc_pixels(size_t size)
{
    return IMG_AllocPixels(size);
}

static void img_free_pixels(void *ptr)
{
    IMG_FreePixels(ptr);
}

/*
====================================================================

IMAGE FLOOD FILLING

====================================================================
*/

typedef struct {
    uint16_t    x, y;
} floodfill_t;

// must be a power of 2
#define FLOODFILL_FIFO_SIZE 0x1000
#define FLOODFILL_FIFO_MASK (FLOODFILL_FIFO_SIZE - 1)

#define FLOODFILL_STEP(off, dx, dy)                     \
    do {                                                \
        if (pos[off] == fillcolor) {                    \
            pos[off] = 255;                             \
            fifo[inpt].x = x + (dx);                    \
            fifo[inpt].y = y + (dy);                    \
            inpt = (inpt + 1) & FLOODFILL_FIFO_MASK;    \
        } else if (pos[off] != 255) {                   \
            fdc = pos[off];                             \
        }                                               \
    } while (0)

/*
=================
IMG_FloodFill

Fill background pixels so mipmapping doesn't have haloes
=================
*/
static void IMG_FloodFill(byte *skin, int skinwidth, int skinheight)
{
    byte                fillcolor = *skin; // assume this is the pixel to fill
    floodfill_t         fifo[FLOODFILL_FIFO_SIZE];
    int                 inpt = 0, outpt = 0;
    int                 filledcolor = 0; // FIXME: fixed black

    // can't fill to filled color or to transparent color
    // (used as visited marker)
    if (fillcolor == filledcolor || fillcolor == 255)
        return;

    fifo[inpt].x = 0, fifo[inpt].y = 0;
    inpt = (inpt + 1) & FLOODFILL_FIFO_MASK;

    while (outpt != inpt) {
        int         x = fifo[outpt].x, y = fifo[outpt].y;
        int         fdc = filledcolor;
        byte        *pos = &skin[x + skinwidth * y];

        outpt = (outpt + 1) & FLOODFILL_FIFO_MASK;

        if (x > 0) FLOODFILL_STEP(-1, -1, 0);
        if (x < skinwidth - 1) FLOODFILL_STEP(1, 1, 0);
        if (y > 0) FLOODFILL_STEP(-skinwidth, 0, -1);
        if (y < skinheight - 1) FLOODFILL_STEP(skinwidth, 0, 1);

        skin[x + skinwidth * y] = fdc;
    }
}

/*
===============
IMG_Unpack8
===============
*/
static int IMG_Unpack8(uint32_t *out, const uint8_t *in, int width, int height)
{
    int         x, y, p;
    bool        has_alpha = false;

    for (y = 0; y < height; y++) {
        for (x = 0; x < width; x++) {
            p = *in;
            if (p == 255) {
                has_alpha = true;
                // transparent, so scan around for another color
                // to avoid alpha fringes
                if (y > 0 && *(in - width) != 255)
                    p = *(in - width);
                else if (y < height - 1 && *(in + width) != 255)
                    p = *(in + width);
                else if (x > 0 && *(in - 1) != 255)
                    p = *(in - 1);
                else if (x < width - 1 && *(in + 1) != 255)
                    p = *(in + 1);
                else if (y > 0 && x > 0 && *(in - width - 1) != 255)
                    p = *(in - width - 1);
                else if (y > 0 && x < width - 1 && *(in - width + 1) != 255)
                    p = *(in - width + 1);
                else if (y < height - 1 && x > 0 && *(in + width - 1) != 255)
                    p = *(in + width - 1);
                else if (y < height - 1 && x < width - 1 && *(in + width + 1) != 255)
                    p = *(in + width + 1);
                else
                    p = 0;
                // copy rgb components
                *out = COLOR_SETA_U8(COLOR_U32(d_8to24table[p]), 0).u32;
            } else {
                *out = d_8to24table[p];
            }
            in++;
            out++;
        }
    }

    if (has_alpha)
        return IF_PALETTED | IF_TRANSPARENT;

    return IF_PALETTED | IF_OPAQUE;
}

/*
=================================================================

PCX LOADING

=================================================================
*/

#define PCX_PALETTE_SIZE    768

static int uncompress_pcx(sizebuf_t *s, int scan, byte *pix)
{
    for (int x = 0; x < scan;) {
        int dataByte, runLength;

        if ((dataByte = SZ_ReadByte(s)) == -1)
            return Q_ERR_UNEXPECTED_EOF;

        if ((dataByte & 0xC0) == 0xC0) {
            runLength = dataByte & 0x3F;
            if (x + runLength > scan)
                return Q_ERR_OVERRUN;
            if ((dataByte = SZ_ReadByte(s)) == -1)
                return Q_ERR_UNEXPECTED_EOF;
        } else {
            runLength = 1;
        }

        while (runLength--)
            pix[x++] = dataByte;
    }

    return Q_ERR_SUCCESS;
}

static int load_pcx(const byte *rawdata, size_t rawlen,
                    image_t *image, byte *palette, byte **pic)
{
    const dpcx_t    *pcx;
    int             w, h, bytes_per_line;

    //
    // parse the PCX file
    //
    if (rawlen < sizeof(dpcx_t))
        return Q_ERR_FILE_TOO_SMALL;

    pcx = (const dpcx_t *)rawdata;

    if (pcx->manufacturer != 10 || pcx->version != 5)
        return Q_ERR_UNKNOWN_FORMAT;

    if (pcx->encoding != 1 || pcx->bits_per_pixel != 8) {
        Com_SetLastError("Unsupported encoding or bits per pixel");
        return Q_ERR_INVALID_FORMAT;
    }

    w = (LittleShort(pcx->xmax) - LittleShort(pcx->xmin)) + 1;
    h = (LittleShort(pcx->ymax) - LittleShort(pcx->ymin)) + 1;
    if (check_image_size(w, h)) {
        Com_SetLastError("Invalid image dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    if (pcx->color_planes != 1 && (palette || pcx->color_planes != 3)) {
        Com_SetLastError("Unsupported number of color planes");
        return Q_ERR_INVALID_FORMAT;
    }

    bytes_per_line = LittleShort(pcx->bytes_per_line);
    if (bytes_per_line < w) {
        Com_SetLastError("Invalid number of bytes per line");
        return Q_ERR_INVALID_FORMAT;
    }

    //
    // get palette
    //
    if (palette) {
        if (rawlen < PCX_PALETTE_SIZE)
            return Q_ERR_FILE_TOO_SMALL;
        memcpy(palette, rawdata + rawlen - PCX_PALETTE_SIZE, PCX_PALETTE_SIZE);
    }

    //
    // get pixels
    //
    if (image) {
        int bytes_per_scanline = bytes_per_line * pcx->color_planes;
        bool is_pal = pcx->color_planes == 1;
        byte *scanline, *pixels, *out;
        sizebuf_t s;
        int ret = 0;

        SZ_InitRead(&s, rawdata, rawlen);
        s.readcount = offsetof(dpcx_t, data);

        out = pixels = IMG_AllocPixels(w * h * (is_pal ? 1 : 4));
        scanline = IMG_AllocPixels(bytes_per_scanline);

        for (int y = 0; y < h; y++) {
            ret = uncompress_pcx(&s, bytes_per_scanline, scanline);
            if (ret < 0)
                break;
            if (is_pal) {
                memcpy(out, scanline, w);
                out += w;
            } else {
                for (int x = 0; x < w; x++, out += 4) {
                    out[0] = scanline[x];
                    out[1] = scanline[x + bytes_per_line];
                    out[2] = scanline[x + bytes_per_line * 2];
                    out[3] = 255;
                }
            }
        }

        IMG_FreePixels(scanline);

        if (ret < 0) {
            IMG_FreePixels(pixels);
            return ret;
        }

        if (is_pal) {
            if (SZ_Remaining(&s) < PCX_PALETTE_SIZE)
                Com_WPrintf("PCX file %s possibly corrupted\n", image->name);

            bool use_own_palette = Com_GameIsKingpin() &&
                                   rawlen >= PCX_PALETTE_SIZE + 1 &&
                                   rawdata[rawlen - PCX_PALETTE_SIZE - 1] == 0x0C;

            if (image->type == IT_SKIN && !use_own_palette)
                IMG_FloodFill(pixels, w, h);

            *pic = IMG_AllocPixels(w * h * 4);

            if (use_own_palette) {
                const byte *pcx_pal = rawdata + rawlen - PCX_PALETTE_SIZE;
                uint32_t *dst = (uint32_t *)*pic;
                bool alpha_key = (image->type == IT_PIC || image->type == IT_SPRITE);
                bool has_alpha = false;
                for (int i = 0; i < w * h; i++) {
                    byte p = pixels[i];
                    if (alpha_key && p == 255) {
                        has_alpha = true;
                        dst[i] = COLOR_RGBA(0, 0, 0, 0).u32;
                    } else {
                        const byte *c = pcx_pal + p * 3;
                        dst[i] = COLOR_RGB(c[0], c[1], c[2]).u32;
                    }
                }
                image->flags |= IF_PALETTED | (has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
            } else {
                image->flags |= IMG_Unpack8((uint32_t *)*pic, pixels, w, h);
            }

            IMG_FreePixels(pixels);
        } else {
            Com_DWPrintf("%s is a 24-bit PCX file. This is not portable.\n", image->name);
            *pic = pixels;
            image->flags |= IF_OPAQUE;
        }

        image->upload_width = image->width = w;
        image->upload_height = image->height = h;
    }

    return Q_ERR_SUCCESS;
}

IMG_LOAD(PCX)
{
    return load_pcx(rawdata, rawlen, image, NULL, pic);
}

IMG_LOAD(LMP)
{
    int w = 0, h = 0;
    byte *rgba = NULL;
    bool has_alpha = false;
    int ret = Q1_DecodeQPic(rawdata, rawlen, &w, &h, &rgba, &has_alpha);
    if (ret < 0) {
        return ret;
    }
    if (check_image_size((unsigned)w, (unsigned)h)) {
        Z_Free(rgba);
        Com_SetLastError("Invalid .lmp image dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    // Q1_DecodeQPic allocates with Z_Malloc, matching IMG_FreePixels (Z_Free).
    *pic = rgba;

    image->upload_width = image->width = (uint16_t)w;
    image->upload_height = image->height = (uint16_t)h;
    image->flags |= IF_PALETTED | (has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
    return Q_ERR_SUCCESS;
}

IMG_LOAD(M8)
{
    byte *rgba = NULL;
    h2_tex_info_t info;
    bool alpha_key_zero = (image->type == IT_PIC || image->type == IT_FONT ||
                           image->type == IT_SPRITE || (image->flags & IF_TRANSPARENT));
    int ret = H2_DecodeM8(rawdata, rawlen, alpha_key_zero, &rgba, &info);
    if (ret < 0)
        return ret;
    if (check_image_size((unsigned)info.width, (unsigned)info.height)) {
        Z_Free(rgba);
        Com_SetLastError("Invalid .m8 image dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    if (image->type == IT_PIC && !info.has_alpha &&
        Q_stristr(image->name, "sprites/fx/crosshair_")) {
        info.has_alpha = H2_ApplyAdditivePicAlpha(rgba, info.width, info.height);
    }

    // H2_DecodeM8 allocates with Z_Malloc, matching IMG_FreePixels (Z_Free).
    *pic = rgba;

    image->upload_width = image->width = (uint16_t)info.width;
    image->upload_height = image->height = (uint16_t)info.height;
    image->flags |= IF_PALETTED | (info.has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
    return Q_ERR_SUCCESS;
}

IMG_LOAD(M32)
{
    byte *rgba = NULL;
    int width = 0, height = 0;
    bool has_alpha = false;

    if (Com_GameIsSoF()) {
        sof_m32_info_t info;
        int ret = SoF_DecodeM32(rawdata, rawlen, &rgba, &info);
        if (ret < 0 || !rgba)
            return ret < 0 ? ret : Q_ERR_INVALID_FORMAT;
        width = info.width;
        height = info.height;
        has_alpha = info.has_alpha;
    } else {
        h2_tex_info_t info;
        int ret = H2_DecodeM32(rawdata, rawlen, &rgba, &info);
        if (ret < 0 || !rgba)
            return ret < 0 ? ret : Q_ERR_INVALID_FORMAT;
        width = info.width;
        height = info.height;
        has_alpha = info.has_alpha;
    }

    if (check_image_size((unsigned)width, (unsigned)height)) {
        Z_Free(rgba);
        Com_SetLastError("Invalid .m32 image dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    // Both SoF_DecodeM32 and H2_DecodeM32 allocate with Z_Malloc (IMG_FreePixels).
    *pic = rgba;

    image->upload_width = image->width = (uint16_t)width;
    image->upload_height = image->height = (uint16_t)height;
    image->flags |= has_alpha ? IF_TRANSPARENT : IF_OPAQUE;
    return Q_ERR_SUCCESS;
}

IMG_LOAD(BMP)
{
    int w = 0, h = 0;
    bool has_alpha = false;
    if (Com_GameIsDaikatana()) {
        byte *rgba = NULL;
        if (!DK_DecodeBMP(rawdata, rawlen, true,
                          &rgba, &w, &h, &has_alpha) || !rgba) {
            Com_SetLastError("Invalid BMP image");
            return Q_ERR_INVALID_FORMAT;
        }
        if (check_image_size((unsigned)w, (unsigned)h)) {
            free(rgba);
            Com_SetLastError("Invalid image dimensions");
            return Q_ERR_INVALID_FORMAT;
        }

        const size_t bytes = (size_t)w * (size_t)h * 4;
        *pic = IMG_AllocPixels(bytes);
        memcpy(*pic, rgba, bytes);
        free(rgba);
    } else {
        if (!Anox_DecodeBMP(rawdata, rawlen, img_alloc_pixels, pic, &w, &h, &has_alpha)) {
            Com_SetLastError("Invalid BMP image");
            return Q_ERR_INVALID_FORMAT;
        }
        if (check_image_size((unsigned)w, (unsigned)h)) {
            IMG_FreePixels(*pic);
            *pic = NULL;
            Com_SetLastError("Invalid image dimensions");
            return Q_ERR_INVALID_FORMAT;
        }
    }

    image->upload_width = image->width = (uint16_t)w;
    image->upload_height = image->height = (uint16_t)h;
    image->flags |= has_alpha ? IF_TRANSPARENT : IF_OPAQUE;
    return Q_ERR_SUCCESS;
}

/*
=================================================================

WAL LOADING

=================================================================
*/

IMG_LOAD(WAL)
{
    const miptex_t  *mt;
    unsigned        w, h, offset;

    if (DK_IsWalV3(rawdata, rawlen)) {
        int dw = 0, dh = 0;
        byte *rgba = NULL;
        bool has_alpha = false;
        if (!DK_DecodeWAL(rawdata, rawlen, &rgba, &dw, &dh, &has_alpha, NULL) || !rgba) {
            Com_SetLastError("Invalid Daikatana WAL v3 image");
            return Q_ERR_INVALID_FORMAT;
        }
        if (check_image_size((unsigned)dw, (unsigned)dh)) {
            free(rgba);
            Com_SetLastError("Invalid image dimensions");
            return Q_ERR_INVALID_FORMAT;
        }
        const size_t bytes = (size_t)dw * (size_t)dh * 4;
        *pic = IMG_AllocPixels(bytes);
        memcpy(*pic, rgba, bytes);
        free(rgba);
        image->upload_width = image->width = (uint16_t)dw;
        image->upload_height = image->height = (uint16_t)dh;
        image->flags |= IF_PALETTED | (has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
        return Q_ERR_SUCCESS;
    }

    if (rawlen < sizeof(miptex_t))
        return Q_ERR_FILE_TOO_SMALL;

    mt = (const miptex_t *)rawdata;

    w = LittleLong(mt->width);
    h = LittleLong(mt->height);
    if (check_image_size(w, h))  {
        Com_SetLastError("Invalid image dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    offset = LittleLong(mt->offsets[0]);
    if ((uint64_t)offset + w * h > rawlen) {
        Com_SetLastError("Data out of bounds");
        return Q_ERR_INVALID_FORMAT;
    }

    *pic = IMG_AllocPixels(w * h * 4);

    image->upload_width = image->width = w;
    image->upload_height = image->height = h;
    image->flags |= IMG_Unpack8((uint32_t *)*pic, rawdata + offset, w, h);

    return Q_ERR_SUCCESS;
}

IMG_LOAD(SWL)
{
    sin_swl_info_t info;
    byte *rgba = NULL;

    if (!Sin_DecodeSWL(rawdata, rawlen, &info, &rgba) || !rgba) {
        Com_SetLastError("Invalid SWL texture");
        return Q_ERR_INVALID_FORMAT;
    }

    if (check_image_size(info.width, info.height)) {
        Z_Free(rgba);
        Com_SetLastError("Invalid SWL image dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    // Sin_DecodeSWL allocates with Z_Malloc, matching IMG_FreePixels (Z_Free).
    *pic = rgba;

    image->upload_width = image->width = (uint16_t)info.width;
    image->upload_height = image->height = (uint16_t)info.height;
    image->flags |= IF_PALETTED | (info.has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
    return Q_ERR_SUCCESS;
}

IMG_LOAD(DDS)
{
    bool has_alpha = false;
    int width = 0;
    int height = 0;
    int ret = R_DecodeDDS(rawdata, rawlen,
                          &width, &height,
                          pic, &has_alpha, img_alloc_pixels);
    if (ret < 0)
        return ret;

    image->upload_width = image->width = width;
    image->upload_height = image->height = height;
    image->flags |= has_alpha ? IF_TRANSPARENT : IF_OPAQUE;

    return Q_ERR_SUCCESS;
}

IMG_LOAD(KTX2)
{
    r_compressed_image_t cimg;
    memset(&cimg, 0, sizeof(cimg));
    int ret = R_ParseKTX2(rawdata, rawlen, &cimg, img_alloc_pixels, img_free_pixels);
    if (ret < 0)
        return ret;

    bool has_alpha = false;
    ret = R_DecodeCompressedToRGBA(&cimg, pic, &has_alpha, img_alloc_pixels);
    uint32_t width = cimg.width;
    uint32_t height = cimg.height;
    R_FreeCompressedImage(&cimg, img_free_pixels);
    if (ret < 0)
        return ret;

    if (check_image_size(width, height)) {
        IMG_FreePixels(*pic);
        *pic = NULL;
        return Q_ERR_INVALID_FORMAT;
    }

    image->upload_width = image->width = (uint16_t)width;
    image->upload_height = image->height = (uint16_t)height;
    image->flags |= has_alpha ? IF_TRANSPARENT : IF_OPAQUE;

    return Q_ERR_SUCCESS;
}

/*
=========================================================

TARGA IMAGES (consolidated onto shared R_ImageCodec, PERF-08)

=========================================================
*/

#if USE_TGA

#define TARGA_HEADER_SIZE  18

IMG_LOAD(TGA)
{
    if (rawlen < TARGA_HEADER_SIZE)
        return Q_ERR_FILE_TOO_SMALL;

    int w = 0, h = 0;
    byte *pixels = NULL;
    bool has_alpha = false;
    if (!R_ImageCodec_DecodeMemory(rawdata, rawlen, ".tga", &w, &h, &pixels, &has_alpha)) {
        return Q_ERR_INVALID_FORMAT;
    }
    if (check_image_size((unsigned)w, (unsigned)h)) {
        Z_Free(pixels);
        Com_SetLastError("Invalid image dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    *pic = pixels;
    image->upload_width = image->width = (uint16_t)w;
    image->upload_height = image->height = (uint16_t)h;

    if (rawdata[2] == 1 || rawdata[2] == 9)
        image->flags |= IF_PALETTED;
    image->flags |= has_alpha ? IF_TRANSPARENT : IF_OPAQUE;
    return Q_ERR_SUCCESS;
}

static int IMG_SaveTGA(const screenshot_t *s)
{
    byte header[TARGA_HEADER_SIZE] = { 0 };

    header[ 2] = 2;     // uncompressed type
    WL16(&header[12], s->width);
    WL16(&header[14], s->height);
    header[16] = 24;    // pixel size

    if (!fwrite(&header, sizeof(header), 1, s->fp))
        return Q_ERR_FAILURE;

    byte *row = malloc(s->width * 3);
    if (!row)
        return Q_ERR(ENOMEM);

    int ret = Q_ERR_SUCCESS;
    for (int i = 0; i < s->height; i++) {
        byte *src = s->pixels + i * s->rowbytes;
        byte *dst = row;
        for (int j = 0; j < s->width; j++, src += s->bpp, dst += 3) {
            dst[0] = src[2];
            dst[1] = src[1];
            dst[2] = src[0];
        }
        if (!fwrite(row, s->width * 3, 1, s->fp)) {
            ret = Q_ERR_FAILURE;
            break;
        }
    }

    free(row);
    return ret;
}

#endif // USE_TGA

/*
=========================================================

JPEG IMAGES

=========================================================
*/

#if USE_JPG

typedef struct my_error_mgr {
    struct jpeg_error_mgr   pub;
    jmp_buf                 setjmp_buffer;
    const char              *filename;
} *my_error_ptr;

static void my_output_message_2(j_common_ptr cinfo, bool err_exit)
{
    char buffer[JMSG_LENGTH_MAX];
    my_error_ptr jerr = (my_error_ptr)cinfo->err;

    if (!jerr->filename)
        return;

    (*cinfo->err->format_message)(cinfo, buffer);

    if (err_exit)
        Com_SetLastError(buffer);
    else
        Com_WPrintf("libjpeg: %s: %s\n", jerr->filename, buffer);
}

static void my_output_message(j_common_ptr cinfo)
{
    my_output_message_2(cinfo, false);
}

static void my_error_exit(j_common_ptr cinfo)
{
    my_error_ptr jerr = (my_error_ptr)cinfo->err;

    my_output_message_2(cinfo, true);

    longjmp(jerr->setjmp_buffer, 1);
}

IMG_LOAD(JPG)
{
    int w = 0, h = 0;
    byte *pixels = NULL;
    bool has_alpha = false;
    if (rawlen < 3 || rawdata[0] != 0xff || rawdata[1] != 0xd8)
        return Q_ERR_UNKNOWN_FORMAT;
    if (!R_ImageCodec_DecodeMemory(rawdata, rawlen, ".jpg", &w, &h, &pixels, &has_alpha))
        return Q_ERR_LIBRARY_ERROR;
    if (check_image_size((unsigned)w, (unsigned)h)) {
        Z_Free(pixels);
        Com_SetLastError("Invalid image dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    image->upload_width = image->width = (uint16_t)w;
    image->upload_height = image->height = (uint16_t)h;
    image->flags |= IF_OPAQUE;
    *pic = pixels;
    return Q_ERR_SUCCESS;
}

static int my_jpeg_compress(j_compress_ptr cinfo, JSAMPARRAY row_pointers, const screenshot_t *s)
{
    my_error_ptr jerr = (my_error_ptr)cinfo->err;

    if (setjmp(jerr->setjmp_buffer))
        return Q_ERR_LIBRARY_ERROR;

    jpeg_create_compress(cinfo);
    jpeg_stdio_dest(cinfo, s->fp);

    cinfo->image_width = s->width;
    cinfo->image_height = s->height;
    cinfo->input_components = s->bpp;
    cinfo->in_color_space = s->bpp == 4 ? JCS_EXT_RGBA : JCS_RGB;

    jpeg_set_defaults(cinfo);
    jpeg_set_quality(cinfo, Q_clip(s->param, 0, 100), TRUE);

    jpeg_start_compress(cinfo, TRUE);
    jpeg_write_scanlines(cinfo, row_pointers, s->height);
    jpeg_finish_compress(cinfo);

    return Q_ERR_SUCCESS;
}

static int IMG_SaveJPG(const screenshot_t *s)
{
    struct jpeg_compress_struct cinfo;
    struct my_error_mgr jerr;
    JSAMPARRAY row_pointers;
    int i, ret;

    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = my_error_exit;
    jerr.pub.output_message = my_output_message;
    jerr.filename = s->async ? NULL : s->filename;

    row_pointers = malloc(sizeof(JSAMPROW) * s->height);
    if (!row_pointers)
        return Q_ERR(ENOMEM);

    for (i = 0; i < s->height; i++)
        row_pointers[i] = (JSAMPROW)(s->pixels + (s->height - i - 1) * s->rowbytes);

    ret = my_jpeg_compress(&cinfo, row_pointers, s);
    free(row_pointers);
    jpeg_destroy_compress(&cinfo);
    return ret;
}

#endif // USE_JPG

/*
=========================================================

PNG IMAGES

=========================================================
*/

#if USE_PNG

typedef struct {
    jmp_buf setjmp_buffer;
    png_const_charp filename;
} my_png_error;

static void my_png_error_fn(png_structp png_ptr, png_const_charp error_msg)
{
    my_png_error *err = png_get_error_ptr(png_ptr);

    if (err->filename)
        Com_SetLastError(error_msg);

    longjmp(err->setjmp_buffer, -1);
}

static void my_png_warning_fn(png_structp png_ptr, png_const_charp warning_msg)
{
    my_png_error *err = png_get_error_ptr(png_ptr);

    if (err->filename)
        Com_WPrintf("libpng: %s: %s\n", err->filename, warning_msg);
}

IMG_LOAD(PNG)
{
    if (rawlen < 8)
        return Q_ERR_FILE_TOO_SMALL;
    if (png_sig_cmp(rawdata, 0, 8))
        return Q_ERR_UNKNOWN_FORMAT;

    int w = 0, h = 0;
    byte *pixels = NULL;
    bool has_alpha = false;
    if (!R_ImageCodec_DecodeMemory(rawdata, rawlen, ".png", &w, &h, &pixels, &has_alpha))
        return Q_ERR_LIBRARY_ERROR;
    if (check_image_size((unsigned)w, (unsigned)h)) {
        Z_Free(pixels);
        Com_SetLastError("Invalid image dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    image->upload_width = image->width = (uint16_t)w;
    image->upload_height = image->height = (uint16_t)h;
    if (rawlen >= 26 && rawdata[25] == 3)
        image->flags |= IF_PALETTED;
    image->flags |= has_alpha ? IF_TRANSPARENT : IF_OPAQUE;
    *pic = pixels;
    return Q_ERR_SUCCESS;
}

static int my_png_write_image(png_structp png_ptr, png_infop info_ptr,
                              png_bytepp row_pointers, const screenshot_t *s)
{
    my_png_error *err = png_get_error_ptr(png_ptr);

    if (setjmp(err->setjmp_buffer))
        return Q_ERR_LIBRARY_ERROR;

    png_init_io(png_ptr, s->fp);
    png_set_IHDR(png_ptr, info_ptr, s->width, s->height, 8, PNG_COLOR_TYPE_RGB,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_set_compression_level(png_ptr, Q_clip(s->param, 0, 9));
    png_set_rows(png_ptr, info_ptr, row_pointers);
    png_write_png(png_ptr, info_ptr, s->bpp == 4 ? PNG_TRANSFORM_STRIP_FILLER_AFTER : 0, NULL);
    return Q_ERR_SUCCESS;
}

static int IMG_SavePNG(const screenshot_t *s)
{
    png_structp png_ptr;
    png_infop info_ptr;
    png_bytepp row_pointers;
    my_png_error my_err;
    int i, ret;

    my_err.filename = s->async ? NULL : s->filename;
    png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING,
                                      (png_voidp)&my_err, my_png_error_fn, my_png_warning_fn);
    if (!png_ptr) {
        if (!s->async)
            Com_SetLastError("png_create_write_struct failed");
        return Q_ERR_LIBRARY_ERROR;
    }

    info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        ret = Q_ERR_FAILURE;
        goto fail;
    }

    row_pointers = malloc(sizeof(png_bytep) * s->height);
    if (!row_pointers) {
        ret = Q_ERR(ENOMEM);
        goto fail;
    }

    for (i = 0; i < s->height; i++)
        row_pointers[i] = (png_bytep)(s->pixels + (s->height - i - 1) * s->rowbytes);

    ret = my_png_write_image(png_ptr, info_ptr, row_pointers, s);
    free(row_pointers);
fail:
    png_destroy_write_struct(&png_ptr, &info_ptr);
    return ret;
}

#endif // USE_PNG

/*
=========================================================

SCREEN SHOTS

=========================================================
*/

#if USE_JPG || USE_PNG
static cvar_t *r_screenshot_format;
static cvar_t *r_screenshot_format_legacy;
static cvar_t *r_screenshot_async;
static cvar_t *r_screenshot_async_legacy;
#endif
#if USE_JPG
static cvar_t *r_screenshot_quality;
static cvar_t *r_screenshot_quality_legacy;
#endif
#if USE_PNG
static cvar_t *r_screenshot_compression;
static cvar_t *r_screenshot_compression_legacy;
#endif

#if USE_TGA || USE_JPG || USE_PNG
static cvar_t *r_screenshot_dir;
static cvar_t *r_screenshot_template;
static cvar_t *r_screenshot_template_legacy;
static cvar_t *r_screenshot_timestamp;

typedef struct {
    cvar_t **primary;
    cvar_t **legacy;
} r_screenshot_alias_t;

static r_screenshot_alias_t r_screenshot_aliases[] = {
#if USE_JPG || USE_PNG
    { &r_screenshot_format, &r_screenshot_format_legacy },
    { &r_screenshot_async, &r_screenshot_async_legacy },
#endif
#if USE_JPG
    { &r_screenshot_quality, &r_screenshot_quality_legacy },
#endif
#if USE_PNG
    { &r_screenshot_compression, &r_screenshot_compression_legacy },
#endif
    { &r_screenshot_template, &r_screenshot_template_legacy },
};

static void r_screenshot_alias_register(void)
{
    for (size_t i = 0; i < q_countof(r_screenshot_aliases); i++) {
        r_screenshot_alias_t *pair = &r_screenshot_aliases[i];
        R_CvarSync_Register(*pair->primary, *pair->legacy, NULL);
    }
}

static void r_screenshot_alias_unregister(void)
{
    for (size_t i = 0; i < q_countof(r_screenshot_aliases); i++) {
        r_screenshot_alias_t *pair = &r_screenshot_aliases[i];
        R_CvarSync_Unregister(*pair->primary, *pair->legacy);
    }
}

static int suffix_pos(const char *s, int ch)
{
    int pos = strlen(s);
    while (pos > 0 && s[pos - 1] == ch)
        pos--;
    return pos;
}

static int parse_template(cvar_t *var, char *buffer, size_t size)
{
    if (FS_NormalizePathBuffer(buffer, var->string, size) < size) {
        FS_CleanupPath(buffer);
        int start = suffix_pos(buffer, 'X');
        int width = strlen(buffer) - start;
        buffer[start] = 0;
        if (width >= 3 && width <= 9)
            return width;
    }

    Com_WPrintf("Bad value '%s' for '%s'. Falling back to '%s'.\n",
                var->string, var->name, var->default_string);
    Cvar_Reset(var);
    Q_strlcpy(buffer, "quake", size);
    return 3;
}

static int copy_screenshot_dir(char *buffer, size_t size)
{
    size_t len = Q_strlcpy(buffer, r_screenshot_dir->string, size);
    if (len >= size)
        return Q_ERR(ENAMETOOLONG);

    for (char *s = buffer; *s; s++) {
        if (*s == '\\')
            *s = '/';
    }

    while (len > 1 && buffer[len - 1] == '/')
        buffer[--len] = 0;

    if (!buffer[0])
        return Q_ERR(EINVAL);

    return Q_ERR_SUCCESS;
}

static int format_screenshot_path(char *buffer, size_t size, const char *name, const char *ext)
{
    if (r_screenshot_dir->string[0]) {
        char dir[MAX_OSPATH];
        int ret = copy_screenshot_dir(dir, sizeof(dir));
        if (ret < 0)
            return ret;

        if (Q_snprintf(buffer, size, "%s/%s%s", dir, name, ext) >= size)
            return Q_ERR(ENAMETOOLONG);
    } else {
        char sdir[MAX_OSPATH];
        if (FS_Storage_GetScreenshotDir(sdir, sizeof(sdir))) {
            if (Q_snprintf(buffer, size, "%s/%s%s", sdir, name, ext) >= size)
                return Q_ERR(ENAMETOOLONG);
        } else {
            if (Q_snprintf(buffer, size, "%s/screenshots/%s%s", fs_gamedir, name, ext) >= size)
                return Q_ERR(ENAMETOOLONG);
        }
    }

    return Q_ERR_SUCCESS;
}

static FILE *IMG_OpenExclusive(const char *path)
{
#ifdef _WIN32
    int flags = _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY;
    int fd = _open(path, flags, _S_IREAD | _S_IWRITE);
    if (fd == -1)
        return NULL;

    FILE *fp = _fdopen(fd, "wb");
    if (!fp)
        _close(fd);

    return fp;
#else
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd == -1)
        return NULL;

    FILE *fp = fdopen(fd, "wb");
    if (!fp)
        close(fd);

    return fp;
#endif
}

static int create_screenshot(char *buffer, size_t size, FILE **f,
                             const char *name, const char *ext)
{
    char temp[MAX_OSPATH];
    int i, ret, width, count;

    if (name && *name) {
        // save to user supplied name
        if (FS_NormalizePathBuffer(temp, name, sizeof(temp)) >= sizeof(temp))
            return Q_ERR(ENAMETOOLONG);

        FS_CleanupPath(temp);

        if ((ret = format_screenshot_path(buffer, size, temp, ext)) < 0)
            return ret;

        if ((ret = FS_CreatePath(buffer)) < 0)
            return ret;

        if (!(*f = fopen(buffer, "wb")))
            return Q_ERRNO;

        return Q_ERR_SUCCESS;
    }

    if (r_screenshot_timestamp && r_screenshot_timestamp->integer) {
        time_t now = time(NULL);
        struct tm *tm_now = localtime(&now);
        const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
        const char *prof_key = (prof && prof->key) ? prof->key : "fntech2";
        const char *map_name = FS_Storage_GetActiveMapName();
        if (!map_name || !map_name[0])
            map_name = Cvar_VariableString("mapname");
        char base[MAX_OSPATH];
        if (tm_now && FS_Storage_FormatAutoScreenshotBase(
                base, sizeof(base), prof_key, map_name,
                tm_now->tm_year + 1900, tm_now->tm_mon + 1, tm_now->tm_mday,
                tm_now->tm_hour, tm_now->tm_min, tm_now->tm_sec)) {
            if ((ret = format_screenshot_path(buffer, size, base, ext)) < 0)
                return ret;
            if ((ret = FS_CreatePath(buffer)) < 0)
                return ret;
            if ((*f = IMG_OpenExclusive(buffer)))
                return Q_ERR_SUCCESS;
            for (i = 1; i < 100; i++) {
                char numbered[MAX_OSPATH];
                if (Q_snprintf(numbered, sizeof(numbered), "%s_%02d", base, i) >= sizeof(numbered))
                    return Q_ERR(ENAMETOOLONG);
                if ((ret = format_screenshot_path(buffer, size, numbered, ext)) < 0)
                    return ret;
                if ((*f = IMG_OpenExclusive(buffer)))
                    return Q_ERR_SUCCESS;
                ret = Q_ERRNO;
                if (ret != Q_ERR(EEXIST))
                    return ret;
            }
            return Q_ERR_OUT_OF_SLOTS;
        }
    }

    width = parse_template(r_screenshot_template, temp, sizeof(temp));

    // create the directory
    if ((ret = format_screenshot_path(buffer, size, temp, "")) < 0)
        return ret;

    if ((ret = FS_CreatePath(buffer)) < 0)
        return ret;

    count = 1;
    for (i = 0; i < width; i++)
        count *= 10;

    // find a file name to save it to
    for (i = 0; i < count; i++) {
        char numbered[MAX_OSPATH];

        if (Q_snprintf(numbered, sizeof(numbered), "%s%0*d", temp, width, i) >= sizeof(numbered))
            return Q_ERR(ENAMETOOLONG);

        if ((ret = format_screenshot_path(buffer, size, numbered, ext)) < 0)
            return ret;

        if ((*f = IMG_OpenExclusive(buffer)))
            return Q_ERR_SUCCESS;

        ret = Q_ERRNO;
        if (ret != Q_ERR(EEXIST))
            return ret;
    }

    return Q_ERR_OUT_OF_SLOTS;
}

static void screenshot_work_cb(void *arg)
{
    screenshot_t *s = arg;
    s->status = s->save_cb(s);
}

static void screenshot_done_cb(void *arg)
{
    screenshot_t *s = arg;

    if (fclose(s->fp) && !s->status)
        s->status = Q_ERRNO;
    Z_Free(s->pixels);

    if (s->status < 0) {
        const char *msg;

        if (s->status == Q_ERR_LIBRARY_ERROR && !s->async)
            msg = Com_GetLastError();
        else
            msg = Q_ErrorString(s->status);

        Com_EPrintf("Couldn't write %s: %s\n", s->filename, msg);
        remove(s->filename);
    } else {
        Com_Printf("Wrote %s\n", s->filename);
    }

    if (s->async) {
        Z_Free(s->filename);
        Z_Free(s);
    }
}

static void make_screenshot(const char *name, const char *ext,
                            save_cb_t save_cb, bool async, int param)
{
    char        buffer[MAX_OSPATH];
    FILE        *fp;
    int         ret;

    ret = create_screenshot(buffer, sizeof(buffer), &fp, name, ext);
    if (ret < 0) {
        Com_EPrintf("Couldn't create screenshot: %s\n", Q_ErrorString(ret));
        return;
    }

    screenshot_t s = {
        .save_cb = save_cb,
        .fp = fp,
        .filename = async ? Z_CopyString(buffer) : buffer,
        .status = -1,
        .param = param,
        .async = async,
    };

    ret = IMG_ReadPixels(&s);
    if (ret < 0) {
        s.status = ret;
        if (s.async) {
            /* s lives on the stack here, so release the heap filename directly
             * and mark non-async before screenshot_done_cb(&s) avoids Z_Free(&s). */
            char *heap_name = s.filename;
            s.filename = buffer;
            s.async = false;
            Z_Free(heap_name);
        }
        screenshot_done_cb(&s);
        return;
    }

    if (async) {
        asyncwork_t work = {
            .work_cb = screenshot_work_cb,
            .done_cb = screenshot_done_cb,
            .cb_arg = Z_CopyStruct(&s),
        };
        Com_QueueAsyncWork(&work);
    } else {
        screenshot_work_cb(&s);
        screenshot_done_cb(&s);
    }
}

#endif // USE_TGA || USE_JPG || USE_PNG

/*
==================
IMG_ScreenShot_f

Standard function to take a screenshot. Saves in default format unless user
overrides format with a second argument. Screenshot name can't be
specified. This function is always compiled in to give a meaningful warning
if no formats are available.
==================
*/
static void IMG_ScreenShot_f(void)
{
#if USE_JPG || USE_PNG
    const char *s;

    if (Cmd_Argc() > 2) {
        Com_Printf("Usage: %s [format]\n", Cmd_Argv(0));
        return;
    }

    if (Cmd_Argc() > 1)
        s = Cmd_Argv(1);
    else
        s = r_screenshot_format->string;
#endif

#if USE_JPG
    if (*s == 'j') {
        make_screenshot(NULL, ".jpg", IMG_SaveJPG,
                        r_screenshot_async->integer > 1,
                        r_screenshot_quality->integer);
        return;
    }
#endif

#if USE_PNG
    if (*s == 'p') {
        make_screenshot(NULL, ".png", IMG_SavePNG,
                        r_screenshot_async->integer > 0,
                        r_screenshot_compression->integer);
        return;
    }
#endif

#if USE_TGA
    make_screenshot(NULL, ".tga", IMG_SaveTGA, false, 0);
#else
    Com_Printf("Can't take screenshot, TGA format not available.\n");
#endif
}

/*
==================
IMG_ScreenShotXXX_f

Specialized function to take a screenshot in specified format. Screenshot name
can be also specified, as well as quality and compression options.
==================
*/

#if USE_TGA
static void IMG_ScreenShotTGA_f(void)
{
    if (Cmd_Argc() > 2) {
        Com_Printf("Usage: %s [name]\n", Cmd_Argv(0));
        return;
    }

    make_screenshot(Cmd_Argv(1), ".tga", IMG_SaveTGA, false, 0);
}
#endif

#if USE_JPG
static void IMG_ScreenShotJPG_f(void)
{
    int quality;

    if (Cmd_Argc() > 3) {
        Com_Printf("Usage: %s [name] [quality]\n", Cmd_Argv(0));
        return;
    }

    if (Cmd_Argc() > 2)
        quality = Q_atoi(Cmd_Argv(2));
    else
        quality = r_screenshot_quality->integer;

    make_screenshot(Cmd_Argv(1), ".jpg", IMG_SaveJPG,
                    r_screenshot_async->integer > 1, quality);
}
#endif

#if USE_PNG
static void IMG_ScreenShotPNG_f(void)
{
    int compression;

    if (Cmd_Argc() > 3) {
        Com_Printf("Usage: %s [name] [compression]\n", Cmd_Argv(0));
        return;
    }

    if (Cmd_Argc() > 2)
        compression = Q_atoi(Cmd_Argv(2));
    else
        compression = r_screenshot_compression->integer;

    make_screenshot(Cmd_Argv(1), ".png", IMG_SavePNG,
                    r_screenshot_async->integer > 0, compression);
}
#endif

static void IMG_ScreenShotPFM_f(void)
{
    char buffer[MAX_OSPATH];
    FILE *fp = NULL;
    int ret;

    if (Cmd_Argc() > 2) {
        Com_Printf("Usage: %s [name]\n", Cmd_Argv(0));
        return;
    }

    ret = create_screenshot(buffer, sizeof(buffer), &fp, Cmd_Argv(1), ".pfm");
    if (ret < 0) {
        Com_EPrintf("Couldn't create PFM screenshot: %s\n", Q_ErrorString(ret));
        return;
    }
    fclose(fp);

    int w = 0, h = 0;
    float *rgb = NULL;
    if (!IMG_ReadLinearFloatPixels(&w, &h, &rgb) || !rgb) {
        Com_EPrintf("Couldn't read linear float pixels for %s\n", buffer);
        remove(buffer);
        return;
    }

    /* GL pixels are already bottom-to-top, matching PFM row order (flip_y = false). */
    const bool ok = R_Hdr_WritePFM(buffer, w, h, rgb, false);
    Z_Free(rgb);
    if (!ok) {
        Com_EPrintf("Couldn't write %s\n", buffer);
        remove(buffer);
        return;
    }
    Com_Printf("Wrote %s (%dx%d linear HDR PFM)\n", buffer, w, h);
}

/*
=========================================================

IMAGE MANAGER

=========================================================
*/

#define RIMAGES_HASH    256

static list_t   r_imageHash[RIMAGES_HASH];

image_t     r_images[MAX_RIMAGES];
int         r_numImages;
static int  r_image_free_hint = R_NUM_AUTO_IMG;

// d_8to24table is defined in src/renderer/renderer.c

static int img_decode_buffer_for_atd(const char *path, byte **out_rgba, int *out_w, int *out_h)
{
    void *raw = NULL;
    int len = FS_LoadFile(path, &raw);
    if (len <= 0 || !raw)
        return Q_ERR(ENOENT);

    const char *ext = COM_FileExtension(path);
    image_t tmp = { 0 };
    Q_strlcpy(tmp.name, path, sizeof(tmp.name));
    byte *pic = NULL;
    int ret = Q_ERR_INVALID_FORMAT;

    if (!Q_stricmp(ext, ".bmp")) {
        bool has_alpha = false;
        int w = 0, h = 0;
        if (Anox_DecodeBMP((const byte *)raw, (size_t)len, img_alloc_pixels, &pic, &w, &h, &has_alpha)) {
            tmp.width = (uint16_t)w;
            tmp.height = (uint16_t)h;
            ret = Q_ERR_SUCCESS;
        }
    } else if (!Q_stricmp(ext, ".pcx")) {
        ret = IMG_LoadPCX((const byte *)raw, (size_t)len, &tmp, &pic);
    }
#if USE_TGA
    else if (!Q_stricmp(ext, ".tga")) {
        ret = IMG_LoadTGA((const byte *)raw, (size_t)len, &tmp, &pic);
    }
#endif
#if USE_PNG
    else if (!Q_stricmp(ext, ".png")) {
        ret = IMG_LoadPNG((const byte *)raw, (size_t)len, &tmp, &pic);
    }
#endif
#if USE_JPG
    else if (!Q_stricmp(ext, ".jpg")) {
        ret = IMG_LoadJPG((const byte *)raw, (size_t)len, &tmp, &pic);
    }
#endif
    else if (!Q_stricmp(ext, ".dds")) {
        ret = IMG_LoadDDS((const byte *)raw, (size_t)len, &tmp, &pic);
    }

    FS_FreeFile(raw);
    if (ret < 0 || !pic || tmp.width < 1 || tmp.height < 1) {
        if (pic)
            IMG_FreePixels(pic);
        return ret < 0 ? ret : Q_ERR_INVALID_FORMAT;
    }

    *out_rgba = pic;
    *out_w = tmp.width;
    *out_h = tmp.height;
    return Q_ERR_SUCCESS;
}

static bool anox_gl_atd_load_rgba(const char *vpath, byte **out_rgba, int *out_w, int *out_h, void *user)
{
    const char *atd_path = (const char *)user;
    if (!vpath || !*vpath)
        return false;

    char atd_dir[MAX_QPATH] = { 0 };
    char atd_root[32] = { 0 };
    if (atd_path && *atd_path) {
        const char *last_slash = strrchr(atd_path, '/');
        if (last_slash) {
            size_t dlen = (size_t)(last_slash - atd_path + 1);
            if (dlen < sizeof(atd_dir)) {
                memcpy(atd_dir, atd_path, dlen);
                atd_dir[dlen] = '\0';
            }
        }
        const char *first_slash = strchr(atd_path, '/');
        if (first_slash) {
            size_t rlen = (size_t)(first_slash - atd_path + 1);
            if (rlen < sizeof(atd_root)) {
                memcpy(atd_root, atd_path, rlen);
                atd_root[rlen] = '\0';
            }
        }
    }

    const char *prefixes[7] = {
        "",
        atd_dir[0] ? atd_dir : NULL,
        atd_root[0] ? atd_root : NULL,
        "textures/",
        "models/",
        "graphics/",
        "gameflow/"
    };
    static const char *const alt_exts[] = { ".tga", ".png", ".pcx", ".bmp" };

    for (size_t p = 0; p < q_countof(prefixes); p++) {
        if (!prefixes[p])
            continue;
        char cand[MAX_QPATH];
        if (Q_snprintf(cand, sizeof(cand), "%s%s", prefixes[p], vpath) >= sizeof(cand))
            continue;
        FS_NormalizePath(cand);
        if (img_decode_buffer_for_atd(cand, out_rgba, out_w, out_h) >= 0)
            return true;

        char stem[MAX_QPATH];
        COM_StripExtension(stem, cand, sizeof(stem));
        for (size_t e = 0; e < q_countof(alt_exts); e++) {
            char alt[MAX_QPATH];
            if (Q_snprintf(alt, sizeof(alt), "%s%s", stem, alt_exts[e]) < sizeof(alt) &&
                img_decode_buffer_for_atd(alt, out_rgba, out_w, out_h) >= 0) {
                return true;
            }
        }
    }
    return false;
}

static void anox_gl_atd_free_rgba(void *ptr)
{
    if (ptr)
        IMG_FreePixels(ptr);
}

IMG_LOAD(ATD)
{
    anox_atd_desc_t desc;
    if (!Anox_ParseATD((const char *)rawdata, rawlen, &desc))
        return Q_ERR_INVALID_FORMAT;

    bool has_alpha = false;
    int width = 0;
    int height = 0;
    if (!Anox_SynthesizeATD(&desc, anox_gl_atd_load_rgba, anox_gl_atd_free_rgba,
                            (void *)image->name, img_alloc_pixels,
                            pic, &width, &height, &has_alpha)) {
        return Q_ERR_INVALID_FORMAT;
    }
    if (check_image_size((unsigned)width, (unsigned)height)) {
        IMG_FreePixels(*pic);
        *pic = NULL;
        return Q_ERR_INVALID_FORMAT;
    }

    image->upload_width = image->width = (uint16_t)width;
    image->upload_height = image->height = (uint16_t)height;
    image->flags |= has_alpha ? IF_TRANSPARENT : IF_OPAQUE;
    return Q_ERR_SUCCESS;
}

static const struct {
    char     ext[5];
    int      (*load)(const byte *, size_t, image_t *, byte **);
    uint32_t ext_bit;
} img_loaders[IM_MAX] = {
    { "pcx",  IMG_LoadPCX,  FS_EXT_BIT_PCX },
    { "wal",  IMG_LoadWAL,  FS_EXT_BIT_WAL },
    { "swl",  IMG_LoadSWL,  FS_EXT_BIT_OTHER },
    { "lmp",  IMG_LoadLMP,  FS_EXT_BIT_LMP },
    { "m8",   IMG_LoadM8,   FS_EXT_BIT_M8 },
    { "m32",  IMG_LoadM32,  FS_EXT_BIT_M32 },
    { "bmp",  IMG_LoadBMP,  FS_EXT_BIT_BMP },
#if USE_TGA
    { "tga",  IMG_LoadTGA,  FS_EXT_BIT_TGA },
#endif
#if USE_JPG
    { "jpg",  IMG_LoadJPG,  FS_EXT_BIT_JPG },
#endif
#if USE_PNG
    { "png",  IMG_LoadPNG,  FS_EXT_BIT_PNG },
#endif
    { "dds",  IMG_LoadDDS,  FS_EXT_BIT_DDS },
    { "ktx2", IMG_LoadKTX2, FS_EXT_BIT_KTX2 },
    { "atd",  IMG_LoadATD,  FS_EXT_BIT_OTHER },
};

/* PERF-08: Negative glowmap lookup cache to avoid repeated FS misses per load */
#define GL_GLOW_MISS_SLOTS 2048u
typedef struct {
    uint64_t hash;
    uint8_t  type;
    bool     occupied;
} gl_glow_miss_entry_t;

static gl_glow_miss_entry_t gl_glow_miss_cache[GL_GLOW_MISS_SLOTS];
static uint64_t             gl_glow_miss_fs_gen;

static uint64_t gl_glow_miss_hash(const char *path, imagetype_t type)
{
    uint64_t h = UINT64_C(14695981039346656037) ^ (uint64_t)type;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        if (c == '\\') c = '/';
        h ^= (uint64_t)c;
        h *= UINT64_C(1099511628211);
    }
    return h ? h : 1u;
}

static bool gl_glow_miss_check(const char *path, imagetype_t type)
{
    uint64_t gen = R_TexLru_GetFsGeneration();
    if (gen != gl_glow_miss_fs_gen) {
        memset(gl_glow_miss_cache, 0, sizeof(gl_glow_miss_cache));
        gl_glow_miss_fs_gen = gen;
        return false;
    }
    uint64_t h = gl_glow_miss_hash(path, type);
    uint32_t mask = GL_GLOW_MISS_SLOTS - 1u;
    for (uint32_t probe = 0; probe < 16u; probe++) {
        uint32_t idx = ((uint32_t)h + probe) & mask;
        if (!gl_glow_miss_cache[idx].occupied)
            return false;
        if (gl_glow_miss_cache[idx].hash == h && gl_glow_miss_cache[idx].type == (uint8_t)type)
            return true;
    }
    return false;
}

static void gl_glow_miss_record(const char *path, imagetype_t type)
{
    uint64_t gen = R_TexLru_GetFsGeneration();
    if (gen != gl_glow_miss_fs_gen) {
        memset(gl_glow_miss_cache, 0, sizeof(gl_glow_miss_cache));
        gl_glow_miss_fs_gen = gen;
    }
    uint64_t h = gl_glow_miss_hash(path, type);
    uint32_t mask = GL_GLOW_MISS_SLOTS - 1u;
    uint32_t slot = (uint32_t)h & mask;
    for (uint32_t probe = 0; probe < 16u; probe++) {
        uint32_t idx = ((uint32_t)h + probe) & mask;
        if (!gl_glow_miss_cache[idx].occupied ||
            (gl_glow_miss_cache[idx].hash == h && gl_glow_miss_cache[idx].type == (uint8_t)type)) {
            slot = idx;
            break;
        }
    }
    gl_glow_miss_cache[slot].hash = h;
    gl_glow_miss_cache[slot].type = (uint8_t)type;
    gl_glow_miss_cache[slot].occupied = true;
}

#if USE_PNG || USE_JPG || USE_TGA || USE_DDS
static imageformat_t    img_search[IM_MAX];
static int              img_total;

static cvar_t   *r_override_textures;
static cvar_t   *r_texture_formats;
static cvar_t   *r_texture_overrides;
#endif

static cvar_t   *r_glowmaps;
static cvar_t   *r_texture_lru_mb;

static const cmd_option_t o_imagelist[] = {
    { "8", "pal", "list paletted images" },
    { "f", "fonts", "list fonts" },
    { "h", "help", "display this help message" },
    { "m", "skins", "list skins" },
    { "p", "pics", "list pics" },
    { "r", "rgb", "list rgb images" },
    { "s", "sprites", "list sprites" },
    { "w", "walls", "list walls" },
    { "x", "missing", "list missing images" },
    { "y", "skies", "list skies" },
    { NULL }
};

static void IMG_List_c(genctx_t *ctx, int argnum)
{
    Cmd_Option_c(o_imagelist, NULL, ctx, argnum);
}

/*
===============
IMG_List_f
===============
*/
static void IMG_List_f(void)
{
    static const char types[8] = "PFMSWY??";
    const image_t   *image;
    const char      *wildcard = NULL;
    bool            missing = false;
    int             paletted = 0;
    int             i, c, mask = 0, count;
    size_t          texels;

    while ((c = Cmd_ParseOptions(o_imagelist)) != -1) {
        switch (c) {
        case 'p': mask |= BIT(IT_PIC);      break;
        case 'f': mask |= BIT(IT_FONT);     break;
        case 'm': mask |= BIT(IT_SKIN);     break;
        case 's': mask |= BIT(IT_SPRITE);   break;
        case 'w': mask |= BIT(IT_WALL);     break;
        case 'y': mask |= BIT(IT_SKY);      break;
        case '8': paletted = 1;             break;
        case 'r': paletted = -1;            break;
        case 'x': missing = true;           break;
        case 'h':
            Cmd_PrintUsage(o_imagelist, "[wildcard]");
            Com_Printf("List registered images.\n");
            Cmd_PrintHelp(o_imagelist);
            Com_Printf(
                "Types legend:\n"
                "P: pics\n"
                "F: fonts\n"
                "M: skins\n"
                "S: sprites\n"
                "W: walls\n"
                "Y: skies\n"
                "\nFlags legend:\n"
                "T: transparent\n"
                "S: scrap\n"
                "G: glowmap\n"
                "*: permanent\n"
            );
            return;
        default:
            return;
        }
    }

    if (cmd_optind < Cmd_Argc())
        wildcard = Cmd_Argv(cmd_optind);

    Com_Printf("------------------\n");
    texels = count = 0;

    for (i = R_NUM_AUTO_IMG, image = r_images + i; i < r_numImages; i++, image++) {
        if (!image->name[0])
            continue;
        if (mask && !(mask & BIT(image->type)))
            continue;
        if (wildcard && !Com_WildCmp(wildcard, image->name))
            continue;
        if ((image->width && image->height) == missing)
            continue;
        if (paletted == 1 && !(image->flags & IF_PALETTED))
            continue;
        if (paletted == -1 && (image->flags & IF_PALETTED))
            continue;

        Com_Printf("%c%c%c%c %4i %4i %s: %s\n",
                   types[image->type > IT_MAX ? IT_MAX : image->type],
                   (image->flags & IF_TRANSPARENT) ? 'T' : ' ',
                   (image->flags & IF_SCRAP) ? 'S' : image->texnum2 ? 'G' : ' ',
                   (image->flags & IF_PERMANENT) ? '*' : ' ',
                   image->upload_width,
                   image->upload_height,
                   (image->flags & IF_PALETTED) ? "PAL" : "RGB",
                   image->name);

        texels += image->upload_width * image->upload_height;
        count++;
    }

    Com_Printf("Total images: %d (out of %d slots)\n", count, r_numImages);
    Com_Printf("Total texels: %zu (not counting mipmaps)\n", texels);
}

static image_t *alloc_image(void)
{
    int i;
    image_t *image, *placeholder = NULL;

    // Fast O(1) free-slot probe from hint before scanning earlier slots
    if (r_image_free_hint < R_NUM_AUTO_IMG)
        r_image_free_hint = R_NUM_AUTO_IMG;
    if (r_image_free_hint < r_numImages) {
        for (i = r_image_free_hint, image = r_images + i; i < r_numImages; i++, image++) {
            if (!image->name[0]) {
                r_image_free_hint = i + 1;
                return image;
            }
            if (!image->upload_width && !image->upload_height && !placeholder)
                placeholder = image;
        }
        r_image_free_hint = r_numImages;
    }

    // allocate new slot if possible without rescanning already-checked prefix
    if (r_numImages < MAX_RIMAGES) {
        image = r_images + r_numImages;
        r_numImages++;
        r_image_free_hint = r_numImages;
        return image;
    }

    // Full table fallback: scan from start for any earlier freed slot or placeholder
    for (i = R_NUM_AUTO_IMG, image = r_images + i; i < r_numImages; i++, image++) {
        if (!image->name[0]) {
            r_image_free_hint = i + 1;
            return image;
        }
        if (!image->upload_width && !image->upload_height && !placeholder)
            placeholder = image;
    }

    // reuse placeholder image if available
    if (placeholder) {
        List_Remove(&placeholder->entry);
        memset(placeholder, 0, sizeof(*placeholder));
        return placeholder;
    }

    // PERF-11: If full, evict oldest unused cross-map LRU texture
    image_t *oldest_lru = NULL;
    for (i = R_NUM_AUTO_IMG, image = r_images + i; i < r_numImages; i++, image++) {
        if (!image->name[0])
            continue;
        if (image->registration_sequence == r_registration_sequence)
            continue;
        if (image->flags & (IF_PERMANENT | IF_SCRAP))
            continue;
        if (!oldest_lru || image->registration_sequence < oldest_lru->registration_sequence) {
            oldest_lru = image;
        }
    }
    if (oldest_lru) {
        MOD_EvictUnusedReferencingImage(oldest_lru);
        List_Remove(&oldest_lru->entry);
        IMG_Unload(oldest_lru);
        memset(oldest_lru, 0, sizeof(*oldest_lru));
        return oldest_lru;
    }

    return NULL;
}

// finds the given image of the given type.
// case and extension insensitive.
static image_t *lookup_image(const char *name,
                             imagetype_t type, unsigned hash, size_t baselen)
{
    image_t *image;

    // look for it
    LIST_FOR_EACH(image_t, image, &r_imageHash[hash], entry) {
        if (image->type != type)
            continue;
        if (image->baselen != baselen)
            continue;
        if (!FS_pathcmpn(image->name, name, baselen))
            return image;
    }

    return NULL;
}

static int try_image_format_ex(imageformat_t fmt, image_t *image, byte **pic,
                               unsigned fs_flags, bool allow_compressed)
{
    void    *data;
    int     ret;

    // load the file
    ret = FS_LoadFileEx(image->name, &data, fs_flags, TAG_FILESYSTEM);
    if (!data)
        return ret;

    // PERF-08/PERF-11: Native GPU BC1-BC7 direct upload for DDS and KTX2
    if (allow_compressed && (fmt == IM_DDS || fmt == IM_KTX2)) {
        uint64_t t_dec = R_LoadPerf_BeginStage();
        r_compressed_image_t cimg;
        memset(&cimg, 0, sizeof(cimg));
        int pret = (fmt == IM_DDS)
            ? R_ParseDDS((const byte *)data, (size_t)ret, &cimg, img_alloc_pixels, img_free_pixels)
            : R_ParseKTX2((const byte *)data, (size_t)ret, &cimg, img_alloc_pixels, img_free_pixels);
        R_LoadPerf_EndStage(LOAD_STAGE_IMAGE_DECODE, t_dec);
        if (pret == Q_ERR_SUCCESS && R_CompressedFormat_IsBC(cimg.format)) {
            uint64_t t_up = R_LoadPerf_BeginStage();
            if (!check_image_size(cimg.width, cimg.height) && IMG_LoadCompressed(image, &cimg)) {
                R_LoadPerf_EndStage(LOAD_STAGE_GPU_UPLOAD, t_up);
                R_LoadPerf_RecordBcnUpload();
                if (fmt == IM_KTX2)
                    R_LoadPerf_RecordKtx2Load();
                R_FreeCompressedImage(&cimg, img_free_pixels);
                FS_FreeFile(data);
                *pic = NULL;
                return fmt;
            }
        }
        // Avoid re-parsing DDS/KTX2 (and re-decompressing KTX2 Zstd) on software fallback
        if (pret == Q_ERR_SUCCESS) {
            uint64_t t_sw = R_LoadPerf_BeginStage();
            bool has_alpha = false;
            int dret = R_DecodeCompressedToRGBA(&cimg, pic, &has_alpha, img_alloc_pixels);
            uint32_t cw = cimg.width;
            uint32_t ch = cimg.height;
            R_FreeCompressedImage(&cimg, img_free_pixels);
            R_LoadPerf_EndStage(LOAD_STAGE_IMAGE_DECODE, t_sw);
            if (dret >= 0) {
                if (check_image_size(cw, ch)) {
                    IMG_FreePixels(*pic);
                    *pic = NULL;
                    FS_FreeFile(data);
                    return Q_ERR_INVALID_FORMAT;
                }
                image->upload_width = image->width = (uint16_t)cw;
                image->upload_height = image->height = (uint16_t)ch;
                image->flags |= has_alpha ? IF_TRANSPARENT : IF_OPAQUE;
                if (fmt == IM_KTX2)
                    R_LoadPerf_RecordKtx2Load();
                FS_FreeFile(data);
                return fmt;
            }
            if (fmt == IM_KTX2) {
                FS_FreeFile(data);
                return dret;
            }
        } else {
            R_FreeCompressedImage(&cimg, img_free_pixels);
            if (fmt == IM_KTX2) {
                FS_FreeFile(data);
                return pret;
            }
        }
    }

    // decompress the image
    uint64_t t_dec = R_LoadPerf_BeginStage();
    ret = img_loaders[fmt].load(data, ret, image, pic);
    R_LoadPerf_EndStage(LOAD_STAGE_IMAGE_DECODE, t_dec);
    if (ret >= 0 && fmt == IM_KTX2)
        R_LoadPerf_RecordKtx2Load();

    FS_FreeFile(data);

    return ret < 0 ? ret : fmt;
}

static int try_image_format(imageformat_t fmt, image_t *image, byte **pic, unsigned fs_flags)
{
    return try_image_format_ex(fmt, image, pic, fs_flags, false);
}

#if USE_PNG || USE_JPG || USE_TGA || USE_DDS

static int try_replace_ext_ex(imageformat_t fmt, image_t *image, byte **pic,
                              unsigned fs_flags, bool allow_compressed)
{
    // replace the extension safely (supports 3- and 4-char extensions like ktx2)
    size_t extlen = strlen(img_loaders[fmt].ext);
    if ((size_t)image->baselen + 1u + extlen >= sizeof(image->name))
        return Q_ERR(ENAMETOOLONG);
    memcpy(image->name + image->baselen + 1, img_loaders[fmt].ext, extlen + 1u);
    return try_image_format_ex(fmt, image, pic, fs_flags, allow_compressed);
}

static int try_replace_ext(imageformat_t fmt, image_t *image, byte **pic, unsigned fs_flags)
{
    return try_replace_ext_ex(fmt, image, pic, fs_flags, false);
}

// tries to load the image with a different extension
static int try_other_formats(imageformat_t orig, image_t *image, byte **pic,
                             unsigned fs_flags, bool allow_compressed,
                             uint32_t stem_exts)
{
    imageformat_t   fmt;
    int             i, ret;
    int             last_err = Q_ERR(ENOENT);

    if (stem_exts == FS_EXT_BIT_NONE)
        return Q_ERR(ENOENT);

    // For Anachronox, prefer procedural/animated .atd definitions before static
    // fallbacks when resolving extensionless/WAL wall/skin references.
    if (Com_GameIsAnachronox() && orig != IM_ATD && (stem_exts & img_loaders[IM_ATD].ext_bit)) {
        ret = try_replace_ext(IM_ATD, image, pic, fs_flags);
        if (ret >= 0)
            return ret;
        if (ret != Q_ERR(ENOENT))
            last_err = ret;
    }

    // Soldier of Fortune stores wall, HUD, and sky textures as .m32
    if (Com_GameIsSoF() && orig != IM_M32 && (stem_exts & img_loaders[IM_M32].ext_bit)) {
        ret = try_replace_ext(IM_M32, image, pic, fs_flags);
        if (ret >= 0)
            return ret;
        if (ret != Q_ERR(ENOENT))
            last_err = ret;
    }

    // search through all the 32-bit formats
#if USE_TGA
    bool tried_tga = (orig == IM_TGA);
#endif
    for (i = 0; i < img_total; i++) {
        fmt = img_search[i];
        if (fmt == orig)
            continue;   // don't retry twice
#if USE_TGA
        if (fmt == IM_TGA)
            tried_tga = true;
#endif
        if (!(stem_exts & img_loaders[fmt].ext_bit))
            continue;

        ret = try_replace_ext_ex(fmt, image, pic, fs_flags, allow_compressed);
        if (ret >= 0)
            return ret; // loaded successfully
        if (ret != Q_ERR(ENOENT))
            last_err = ret; // keep trying fallbacks (e.g. unsupported DX10 DDS -> SWL/WAL)
    }

#if USE_TGA
    // Kingpin assets ship primarily as .tga; always fall back to .tga even if
    // r_textureformats was customized to omit it.
    if (!tried_tga && Com_GameIsKingpin() && (stem_exts & img_loaders[IM_TGA].ext_bit)) {
        ret = try_replace_ext(IM_TGA, image, pic, fs_flags);
        if (ret >= 0)
            return ret;
        if (ret != Q_ERR(ENOENT))
            last_err = ret;
    }
#endif

    if (Com_GameIsHeretic2()) {
        static const imageformat_t h2_fmts[] = { IM_M32, IM_M8 };
        for (i = 0; i < (int)q_countof(h2_fmts); i++) {
            fmt = h2_fmts[i];
            if (fmt == orig || !(stem_exts & img_loaders[fmt].ext_bit))
                continue;
            ret = try_replace_ext(fmt, image, pic, fs_flags);
            if (ret >= 0)
                return ret;
            if (ret != Q_ERR(ENOENT))
                last_err = ret;
        }
    }

    if (Com_GameIsAnachronox() && orig != IM_BMP && (stem_exts & img_loaders[IM_BMP].ext_bit)) {
        ret = try_replace_ext(IM_BMP, image, pic, fs_flags);
        if (ret >= 0)
            return ret;
        if (ret != Q_ERR(ENOENT))
            last_err = ret;
    }

    // fall back to 8-bit formats
    if (image->type == IT_WALL)
        fmt = Com_GameIsSiN() ? IM_SWL : IM_WAL;
    else
        fmt = IM_PCX;
    if (fmt != orig && (stem_exts & img_loaders[fmt].ext_bit)) {
        ret = try_replace_ext(fmt, image, pic, fs_flags);
        if (ret >= 0)
            return ret;
        if (ret != Q_ERR(ENOENT))
            last_err = ret;
    }

    if (Com_GameIsDaikatana()) {
        if (orig != IM_BMP && (stem_exts & img_loaders[IM_BMP].ext_bit)) {
            ret = try_replace_ext(IM_BMP, image, pic, fs_flags);
            if (ret >= 0)
                return ret;
            if (ret != Q_ERR(ENOENT))
                last_err = ret;
        }
        if (orig != IM_WAL && fmt != IM_WAL && (stem_exts & img_loaders[IM_WAL].ext_bit)) {
            ret = try_replace_ext(IM_WAL, image, pic, fs_flags);
            if (ret >= 0)
                return ret;
            if (ret != Q_ERR(ENOENT))
                last_err = ret;
        }
    }

    if (Com_GameIsSoF() && (size_t)image->baselen + 5u < sizeof(image->name)) {
        char ifl_path[MAX_QPATH];
        memcpy(ifl_path, image->name, (size_t)image->baselen);
        memcpy(ifl_path + image->baselen, ".ifl", 5u);
        char *ifl_buf = NULL;
        int ifl_len = FS_LoadFileEx(ifl_path, (void **)&ifl_buf, fs_flags, TAG_RENDERER);
        if (ifl_buf && ifl_len > 0) {
            char base_dir[MAX_QPATH];
            const char *slash = strrchr(ifl_path, '/');
            if (slash) {
                size_t dlen = min((size_t)(slash - ifl_path), sizeof(base_dir) - 1u);
                memcpy(base_dir, ifl_path, dlen);
                base_dir[dlen] = '\0';
            } else {
                base_dir[0] = '\0';
            }
            char resolved[MAX_QPATH];
            bool has_first = SoF_ResolveIFLFirstFrame(ifl_buf, (size_t)ifl_len, base_dir,
                                                      resolved, sizeof(resolved));
            FS_FreeFile(ifl_buf);
            if (has_first) {
                const char *dot = strrchr(resolved, '.');
                imageformat_t ifl_fmt = IM_M32;
                if (dot && dot[1]) {
                    for (int k = 0; k < IM_MAX; k++) {
                        if (!Q_stricmp(dot + 1, img_loaders[k].ext)) {
                            ifl_fmt = (imageformat_t)k;
                            break;
                        }
                    }
                }
                char saved_name[MAX_QPATH];
                int saved_baselen = image->baselen;
                Q_strlcpy(saved_name, image->name, sizeof(saved_name));
                Q_strlcpy(image->name, resolved, sizeof(image->name));
                ret = try_image_format_ex(ifl_fmt, image, pic, fs_flags, allow_compressed);
                Q_strlcpy(image->name, saved_name, sizeof(image->name));
                image->baselen = saved_baselen;
                if (ret >= 0)
                    return ret;
            }
        } else if (ifl_buf) {
            FS_FreeFile(ifl_buf);
        }
    }

    return last_err;
}

static void get_image_dimensions(imageformat_t fmt, image_t *image, unsigned winning_path)
{
    char        buffer[MAX_QPATH];
    qhandle_t   f = 0;
    unsigned    w, h;
    size_t      extlen = strlen(img_loaders[fmt].ext);

    if ((size_t)image->baselen + 1u + extlen >= sizeof(buffer))
        return;

    memcpy(buffer, image->name, image->baselen + 1);
    memcpy(buffer + image->baselen + 1, img_loaders[fmt].ext, extlen + 1u);

    if (winning_path) {
        FS_OpenFile(buffer, &f, FS_MODE_READ | FS_FLAG_LOADFILE | winning_path);
    }
    if (!f && winning_path != FS_PATH_BASE) {
        FS_OpenFile(buffer, &f, FS_MODE_READ | FS_FLAG_LOADFILE | FS_PATH_BASE);
    }
    if (!f)
        return;

    w = h = 0;
    if (fmt == IM_WAL) {
        miptex_t mt;
        if (FS_Read(&mt, sizeof(mt), f) == sizeof(mt)) {
            if (Com_GameIsDaikatana() && ((const byte *)&mt)[0] == DK_WAL_VERSION) {
                w = RL32((const byte *)&mt + 36);
                h = RL32((const byte *)&mt + 40);
            } else {
                w = LittleLong(mt.width);
                h = LittleLong(mt.height);
            }
        }
    } else if (fmt == IM_SWL) {
        byte swl_hdr[72];
        if (FS_Read(swl_hdr, sizeof(swl_hdr), f) == sizeof(swl_hdr)) {
            w = RL32(swl_hdr + 64);
            h = RL32(swl_hdr + 68);
        }
    } else if (fmt == IM_M8 || fmt == IM_M32) {
        byte hdr[H2_M8_HEADER_SIZE];
        size_t need = (fmt == IM_M32) ? H2_M32_HEADER_SIZE : H2_M8_HEADER_SIZE;
        int iw = 0, ih = 0;
        if (FS_Read(hdr, need, f) == (int)need &&
            H2_ReadTextureDimensions(hdr, need, fmt == IM_M32, &iw, &ih)) {
            w = (unsigned)iw;
            h = (unsigned)ih;
        }
    } else if (fmt == IM_BMP) {
        byte hdr[26];
        if (FS_Read(hdr, sizeof(hdr), f) == (int)sizeof(hdr) &&
            hdr[0] == 'B' && hdr[1] == 'M' && RL32(hdr + 14) >= 12u) {
            int32_t bw = (int32_t)RL32(hdr + 18);
            int32_t bh = (int32_t)RL32(hdr + 22);
            if (bw > 0 && bh != 0) {
                w = (unsigned)bw;
                h = (unsigned)(bh < 0 ? -bh : bh);
            }
        }
    } else if (fmt == IM_LMP) {
        byte hdr[8];
        if (FS_Read(hdr, sizeof(hdr), f) == (int)sizeof(hdr)) {
            w = RL32(hdr + 0);
            h = RL32(hdr + 4);
        }
    } else if (fmt == IM_PCX) {
        dpcx_t pcx;
        if (FS_Read(&pcx, sizeof(pcx), f) == sizeof(pcx)) {
            w = (LittleShort(pcx.xmax) - LittleShort(pcx.xmin)) + 1;
            h = (LittleShort(pcx.ymax) - LittleShort(pcx.ymin)) + 1;
        }
    }

    FS_CloseFile(f);

    if (check_image_size(w, h))
        return;

    image->width = w;
    image->height = h;
}

static void add_texture_format(imageformat_t fmt)
{
    // don't let format to be specified more than once
    for (int i = 0; i < img_total; i++)
        if (img_search[i] == fmt)
            return;

    Q_assert(img_total < IM_MAX);
    img_search[img_total++] = fmt;
}

static void r_texture_formats_changed(cvar_t *self)
{
    const char *s;

    // reset the search order
    img_total = 0;

    // parse the string
    s = self->string;
    while (s) {
        char *tok = COM_Parse(&s);
        int i;

        // handle "png jpg tga dds ktx2" format
        for (i = IM_BMP + 1; i <= IM_KTX2; i++) {
            if (!Q_stricmp(tok, img_loaders[i].ext)) {
                add_texture_format(i);
                break;
            }
        }
        if (i <= IM_KTX2)
            continue;

        // handle legacy "pjtd" format
        while (*tok) {
            for (i = IM_BMP + 1; i <= IM_KTX2; i++) {
                if (Q_tolower(*tok) == img_loaders[i].ext[0]) {
                    add_texture_format(i);
                    break;
                }
            }
            tok++;
        }
    }
}

static bool need_override_image(imagetype_t type, imageformat_t fmt)
{
    if (r_override_textures->integer < 1)
        return false;
    if (r_override_textures->integer == 1 && fmt > IM_BMP)
        return false;
    return r_texture_overrides->integer & (1 << type);
}

#endif // USE_PNG || USE_JPG || USE_TGA || USE_DDS

static void print_error(const char *name, imageflags_t flags, int err)
{
    const char *msg;
    int level = PRINT_ERROR;

    switch (err) {
    case Q_ERR_INVALID_FORMAT:
    case Q_ERR_LIBRARY_ERROR:
        msg = Com_GetLastError();
        break;
    case Q_ERR(ENOENT):
        if (flags == -1) {
            return;
        } else if (Com_GameIsAnachronox() && !COM_DEVELOPER &&
                   (!Q_stricmpn(name, "graphics/m_", 11) ||
                    !Q_stricmpn(name, "graphics/ch", 11))) {
            return;
        } else if ((flags & (IF_PERMANENT | IF_OPTIONAL)) == IF_PERMANENT) {
            // ugly hack for console code
            if (strcmp(name, "pics/conchars.pcx"))
                level = PRINT_WARNING;
        } else if (COM_DEVELOPER >= 2) {
            level = PRINT_DEVELOPER;
        } else {
            return;
        }
        // fall through
    default:
        msg = Q_ErrorString(err);
        break;
    }

    Com_LPrintf(level, "Couldn't load %s: %s\n", Com_MakePrintable(name), msg);
}

static int load_image_data(image_t *image, imageformat_t fmt, bool need_dimensions,
                           byte **pic, bool allow_compressed)
{
    int ret = Q_ERR(ENOENT);
    unsigned winning_path = 0;
    const unsigned path_passes[2] = { FS_PATH_GAME, FS_PATH_BASE };
    char orig_name[MAX_QPATH];

    Q_strlcpy(orig_name, image->name, sizeof(orig_name));

#if USE_PNG || USE_JPG || USE_TGA || USE_DDS
    if (Com_GameIsPaintball2()) {
        char hr4_path[MAX_QPATH];
        if (Paintball2_BuildHr4Path(image->name, hr4_path, sizeof(hr4_path))) {
            image_t hr4_img;
            memset(&hr4_img, 0, sizeof(hr4_img));
            Q_strlcpy(hr4_img.name, hr4_path, sizeof(hr4_img.name));
            hr4_img.baselen = (size_t)(COM_FileExtension(hr4_img.name) - hr4_img.name);
            hr4_img.type = image->type;
            hr4_img.flags = image->flags;

            int hr4_ret = Q_ERR(ENOENT);
            const int start_pass = FS_IsModActive() ? 0 : 1;
            for (int p = start_pass; p < 2 && hr4_ret == Q_ERR(ENOENT); p++) {
                for (int i = 0; i < img_total; i++) {
                    hr4_ret = try_replace_ext(img_search[i], &hr4_img, pic, path_passes[p]);
                    if (hr4_ret != Q_ERR(ENOENT))
                        break;
                }
            }
            if (hr4_ret >= 0) {
                image->upload_width = hr4_img.upload_width;
                image->upload_height = hr4_img.upload_height;
                image->flags = hr4_img.flags;
                image->width = (uint16_t)max(1, (int)hr4_img.upload_width / 4);
                image->height = (uint16_t)max(1, (int)hr4_img.upload_height / 4);
                if (need_dimensions) {
                    int lw = image->width;
                    int lh = image->height;
                    if (Paintball2_OverrideLogicalDimensions(image->name, &lw, &lh)) {
                        image->width = (uint16_t)lw;
                        image->height = (uint16_t)lh;
                    }
                }
                return hr4_ret;
            }
        }
    }

    // Search active mod paths (FS_PATH_GAME) across override + original formats
    // before falling back to base-game paths (FS_PATH_BASE) so base hi-res packs
    // never shadow custom mod textures or UI pics. Skip the mod pass when no mod
    // is active to avoid redundant miss probes on every texture load.
    FS_RefreshDirtyDirIndices();
    char stem_buf[MAX_QPATH];
    if (image->baselen < sizeof(stem_buf)) {
        memcpy(stem_buf, orig_name, image->baselen);
        stem_buf[image->baselen] = '\0';
    } else {
        stem_buf[0] = '\0';
    }

    uint32_t winning_stem_exts = UINT32_MAX;
    const int start_pass = FS_IsModActive() ? 0 : 1;
    for (int p = start_pass; p < 2; p++) {
        unsigned pflag = path_passes[p];
        uint32_t stem_exts = stem_buf[0] ? FS_QueryStemExts(stem_buf, pflag) : UINT32_MAX;
        if (stem_exts == FS_EXT_BIT_NONE) {
            continue;
        }
        Q_strlcpy(image->name, orig_name, sizeof(image->name));

        if (fmt == IM_MAX) {
            // unknown extension, but give it a chance to load anyway
            ret = try_other_formats(IM_MAX, image, pic, pflag, allow_compressed, stem_exts);
        } else if (need_override_image(image->type, fmt)) {
            // forcibly replace the extension within this search-path tier; fall back
            // to the original format if no override or generic 8-bit fallback matched
            // (e.g. .lmp, non-wall .swl, .bmp)
            ret = try_other_formats(IM_MAX, image, pic, pflag, allow_compressed, stem_exts);
            if (ret == Q_ERR(ENOENT) && (stem_exts & img_loaders[fmt].ext_bit)) {
                Q_strlcpy(image->name, orig_name, sizeof(image->name));
                ret = try_image_format_ex(fmt, image, pic, pflag, allow_compressed);
            }
        } else {
            // first try with original extension
            ret = (stem_exts & img_loaders[fmt].ext_bit)
                ? try_image_format_ex(fmt, image, pic, pflag, allow_compressed)
                : Q_ERR(ENOENT);
            if (ret == Q_ERR(ENOENT)) {
                // retry with remaining extensions within this search-path tier
                ret = try_other_formats(fmt, image, pic, pflag, allow_compressed, stem_exts);
            }
        }

        if (ret != Q_ERR(ENOENT)) {
            winning_path = pflag;
            winning_stem_exts = stem_exts;
            break;
        }
    }

    if (fmt == IM_MAX && ret == Q_ERR(ENOENT)) {
        // not found, change error to invalid path
        ret = Q_ERR_INVALID_PATH;
    }

    // if we are replacing 8-bit texture with a higher resolution 32-bit
    // texture, we need to recover original image dimensions from the winning tier
    if (need_dimensions && fmt <= IM_BMP && ret > IM_BMP) {
        uint32_t dim_exts = winning_stem_exts;
        if (winning_path != FS_PATH_BASE && stem_buf[0]) {
            dim_exts |= FS_QueryStemExts(stem_buf, FS_PATH_BASE);
        }
        if (dim_exts & img_loaders[fmt].ext_bit) {
            get_image_dimensions(fmt, image, winning_path);
        }
    }
#else
    if (fmt == IM_MAX)
        ret = Q_ERR_INVALID_PATH;
    else
        ret = try_image_format_ex(fmt, image, pic, FS_PATH_ANY, allow_compressed);
#endif

    if (ret >= 0 && need_dimensions && Com_GameIsPaintball2()) {
        int lw = image->width;
        int lh = image->height;
        if (Paintball2_OverrideLogicalDimensions(image->name, &lw, &lh)) {
            image->width = (uint16_t)lw;
            image->height = (uint16_t)lh;
        }
    }

    return ret;
}

// Glow companions are conventionally named *_glow.pcx. They are separate
// material data, not a fallback for the base wall, so an absent PCX must not
// fall through to a same-stem WAL. Preserve the configured truecolour
// replacement preference, then try the canonical PCX itself, checking mod paths
// before base paths.
static int load_glow_image_data(image_t *image, byte **pic)
{
    const unsigned path_passes[2] = { FS_PATH_GAME, FS_PATH_BASE };
    char canonical_name[MAX_QPATH];
    char stem_buf[MAX_QPATH];
    int ret = Q_ERR(ENOENT);

    Q_strlcpy(canonical_name, image->name, sizeof(canonical_name));
    if (image->baselen < sizeof(stem_buf)) {
        memcpy(stem_buf, canonical_name, image->baselen);
        stem_buf[image->baselen] = '\0';
    } else {
        stem_buf[0] = '\0';
    }

    FS_RefreshDirtyDirIndices();
    const int start_pass = FS_IsModActive() ? 0 : 1;
    for (int p = start_pass; p < 2; p++) {
        unsigned pflag = path_passes[p];
        uint32_t stem_exts = stem_buf[0] ? FS_QueryStemExts(stem_buf, pflag) : UINT32_MAX;
        if (stem_exts == FS_EXT_BIT_NONE) {
            continue;
        }
        Q_strlcpy(image->name, canonical_name, sizeof(image->name));

#if USE_PNG || USE_JPG || USE_TGA || USE_DDS
        if (need_override_image(image->type, IM_PCX)) {
            for (int i = 0; i < img_total; i++) {
                if (!(stem_exts & img_loaders[img_search[i]].ext_bit)) {
                    continue;
                }
                ret = try_replace_ext(img_search[i], image, pic, pflag);
                if (ret != Q_ERR(ENOENT)) {
                    return ret;
                }
            }
            Q_strlcpy(image->name, canonical_name, sizeof(image->name));
        }
#endif

        if (stem_exts & img_loaders[IM_PCX].ext_bit) {
            ret = try_image_format(IM_PCX, image, pic, pflag);
            if (ret != Q_ERR(ENOENT)) {
                return ret;
            }
        }
    }

    return ret;
}

static void check_for_glow_map(image_t *image)
{
    extern cvar_t *gl_shaders;
    imagetype_t type = image->type;
    byte *glow_pic;
    size_t len;
    int ret;

    // glow maps are not supported in legacy mode due to
    // various corner cases that are not worth taking care of
    if (!gl_shaders->integer)
        return;

    // use a temporary image_t to hold glow map stuff.
    // it doesn't need to be registered.
    image_t temporary = {
        .type = type,
        .flags = IF_TURBULENT,  // avoid post-processing
    };

    COM_StripExtension(temporary.name, image->name, sizeof(temporary.name));
    len = Q_strlcat(temporary.name, "_glow.pcx", sizeof(temporary.name));
    if (len >= sizeof(temporary.name))
        return;
    temporary.baselen = len - 4;

    if (gl_glow_miss_check(temporary.name, type))
        return;

    // load the pic from disk
    glow_pic = NULL;

    ret = load_glow_image_data(&temporary, &glow_pic);
    if (ret < 0) {
        if (ret == Q_ERR(ENOENT))
            gl_glow_miss_record(temporary.name, type);
        print_error(temporary.name, -1, ret);
        return;
    }

    // post-process data;
    // - model glowmaps should be premultiplied
    // - wal glowmaps just use the alpha, so the RGB channels are ignored
    if (type == IT_SKIN) {
        int size = temporary.upload_width * temporary.upload_height;
        byte *dst = glow_pic;

        for (int i = 0; i < size; i++, dst += 4) {
            float alpha = dst[3] / 255.0f;
            dst[0] *= alpha;
            dst[1] *= alpha;
            dst[2] *= alpha;
        }
    }

    IMG_Load(&temporary, glow_pic);
    image->texnum2 = temporary.texnum;

    Z_Free(glow_pic);
}

static void load_special_image(image_t *image, byte **pic) {
    image->width = image->height = image->upload_width = image->upload_height = 1;
    byte *p = *pic = Z_Malloc(4);
    p[0] = p[1] = p[2] = p[3] = 0xFF;
}

static inline bool img_path_char_ok(int c)
{
    if (!Q_isprint(c))
        return false;
#ifdef _WIN32
    if (strchr("<>:\"|?*", c))
        return false;
#endif
    return true;
}

static bool img_path_has_invalid_chars(const char *name, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        int c = (unsigned char)name[i];
        if (!c)
            break;
        if (!img_path_char_ok(c))
            return true;
    }
    return false;
}

static size_t img_sanitize_path(char *dst, size_t size, const char *src, size_t len)
{
    size_t out = 0;

    if (!size)
        return 0;

    for (size_t i = 0; i < len; i++) {
        int c = (unsigned char)src[i];
        if (!c)
            break;
        if (!img_path_char_ok(c))
            continue;
        if (out + 1 >= size)
            break;
        dst[out++] = (char)c;
    }

    while (out > 0 && (unsigned char)dst[out - 1] <= ' ')
        out--;

    dst[out] = 0;
    return out;
}

// finds or loads the given image, adding it to the hash table.
static image_t *find_or_load_image(const char *name, size_t len,
                                   imagetype_t type, imageflags_t flags)
{
    image_t         *image;
    byte            *pic;
    unsigned        hash;
    size_t          baselen;
    imageformat_t   fmt;
    int             ret;
    char            trimmed[MAX_QPATH];
    size_t          trimmed_len;
    char            sanitized[MAX_QPATH];
    size_t          sanitized_len;

    trimmed_len = len;
    if (trimmed_len >= MAX_QPATH) {
        ret = Q_ERR(ENAMETOOLONG);
        goto fail;
    }

    while (trimmed_len > 0 && (unsigned char)name[trimmed_len - 1] <= ' ')
        trimmed_len--;
    if (trimmed_len == 0) {
        ret = Q_ERR_INVALID_PATH;
        goto fail;
    }

    if (trimmed_len != len) {
        memcpy(trimmed, name, trimmed_len);
        trimmed[trimmed_len] = 0;
        name = trimmed;
        len = trimmed_len;
    }

    if (img_path_has_invalid_chars(name, len)) {
        sanitized_len = img_sanitize_path(sanitized, sizeof(sanitized), name, len);
        if (sanitized_len == 0) {
            ret = Q_ERR_INVALID_PATH;
            goto fail;
        }
        name = sanitized;
        len = sanitized_len;
    }

    Q_assert(len < MAX_QPATH);
    baselen = COM_FileExtension(name) - name;

    // must have an extension and at least 1 char of base name
    if (baselen < 1 || name[baselen] != '.') {
        ret = Q_ERR_INVALID_PATH;
        goto fail;
    }

    hash = FS_HashPathLen(name, baselen, RIMAGES_HASH);

    image = lookup_image(name, type, hash, baselen);
    // GL_UploadSkyboxSide writes into one shared cubemap. Its six cache
    // entries own no texture. Another map (or a console sky change) can
    // replace the pixels while these entries are still in the image LRU.
    const imageflags_t side = IF_CUBEMAP | IF_TURBULENT;
    if (image && type == IT_SKY && (flags & side) == side &&
        (image->flags & side) == side && !image->texnum && image->upload_width) {
        List_Remove(&image->entry);
        memset(image, 0, sizeof(*image));
    } else if (image) {
        if (image->registration_sequence != r_registration_sequence &&
            image->upload_width && image->upload_height) {
            R_LoadPerf_RecordLruHit(true);
        }
        image->registration_sequence = r_registration_sequence;
        if (image->upload_width && image->upload_height) {
            image->flags |= flags & IF_PERMANENT;
            return image;
        }
        return NULL;
    }
    R_LoadPerf_RecordLruHit(false);

    if (!image)
        image = alloc_image();
    if (!image) {
        ret = Q_ERR_OUT_OF_SLOTS;
        goto fail;
    }

    // fill in some basic info
    memcpy(image->name, name, len + 1);
    image->baselen = baselen;
    image->type = type;
    image->flags = flags;
    image->registration_sequence = r_registration_sequence;

    if (!(flags & IF_SPECIAL)) {
        // find out original extension
        for (fmt = 0; fmt < IM_MAX; fmt++)
            if (!Q_stricmp(image->name + image->baselen + 1, img_loaders[fmt].ext))
                break;

        // load the pic from disk
        pic = NULL;
        bool allow_compressed = !(flags & (IF_CUBEMAP | IF_CLASSIC_SKY));

        if (flags & IF_KEEP_EXTENSION) {
            // direct load requested (for testing code)
            if (fmt == IM_MAX)
                ret = Q_ERR_INVALID_PATH;
            else
                ret = try_image_format_ex(fmt, image, &pic, FS_PATH_ANY, allow_compressed);
        } else {
            ret = load_image_data(image, fmt, true, &pic, allow_compressed);
        }

        if (ret < 0) {
            print_error(image->name, flags, ret);
            if (flags & IF_PERMANENT) {
                memset(image, 0, sizeof(*image));
            } else {
                // don't reload temp pics every frame
                image->upload_width = image->upload_height = 0;
                List_Append(&r_imageHash[hash], &image->entry);
            }
            return NULL;
        }

        image->aspect = (float)image->upload_width / image->upload_height;
        image->fs_generation = R_TexLru_GetFsGeneration();
    } else {
        load_special_image(image, &pic);
        image->fs_generation = R_TexLru_GetFsGeneration();
    }

    List_Append(&r_imageHash[hash], &image->entry);
    
    if (!(flags & IF_SPECIAL)) {
        // check for glow maps
        if (r_glowmaps->integer && (type == IT_SKIN || type == IT_WALL))
            check_for_glow_map(image);
    }

    const int pic_w = image->upload_width;
    const int pic_h = image->upload_height;
    const bool pbr_want = R_Material_IsActive() && (type == IT_WALL || type == IT_SKIN) &&
                          !(flags & IF_SPECIAL);
    const bool pbr_pre = pbr_want && !image->texnum && pic && pic_w > 0 && pic_h > 0;
    if (pbr_pre) {
        /* Synthesize/load PBR maps from the clean pre-upload RGBA buffer using its
         * true decoded dimensions (upload_width x upload_height), before IMG_Load
         * can mutate pic in-place during lightscale/mipmap generation. */
        GL_PBR_EnsureImage(image, pic, pic_w, pic_h, 0, 0);
    }

    if (image->texnum) {
        // Already uploaded directly on GPU via IMG_LoadCompressed (PERF-08).
    } else if (type == IT_SKY && flags & IF_CLASSIC_SKY) {
        // upload the top half of the image (solid)
        image->height /= 2;
        image->upload_height /= 2;

        IMG_Load(image, pic + (image->width * image->height * 4));

        // upload the bottom half (alpha)
        image_t temporary = {
            .type = type,
            .flags = flags,
            .width = image->width,
            .height = image->height,
            .upload_width = image->upload_width,
            .upload_height = image->upload_height
        };

        IMG_Load(&temporary, pic);
        image->texnum2 = temporary.texnum;
    } else {
        // upload the image
        IMG_Load(image, pic);
    }

    if (pbr_want && !pbr_pre) {
        GL_PBR_EnsureImage(image, NULL, 0, 0, 0, 0);
    }

    // don't need pics in memory after GL upload
    Z_Free(pic);

    return image;

fail:
    print_error(name, flags, ret);
    return NULL;
}

image_t *IMG_Find(const char *name, imagetype_t type, imageflags_t flags)
{
    char buffer[MAX_QPATH];
    image_t *image;
    size_t len;

    Q_assert(name);

    // path MUST never overflow
    len = FS_NormalizePathBuffer(buffer, name, sizeof(buffer));
    image = find_or_load_image(buffer, len, type, flags);

    // missing (or invalid) sky texture will use default sky
    if (type == IT_SKY) {
        if (!image)
            return R_SKYTEXTURE;
        if (~image->flags & flags & IF_CUBEMAP)
            return R_SKYTEXTURE;
    }

    if (!image)
        return R_NOTEXTURE;
    return image;
}

bool IMG_DecodeRgbaForPbr(const image_t *image, int *out_w, int *out_h, byte **out_rgba)
{
    if (!image || !image->name[0] || !out_w || !out_h || !out_rgba) {
        return false;
    }
    *out_w = 0;
    *out_h = 0;
    *out_rgba = NULL;

    image_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    Q_strlcpy(tmp.name, image->name, sizeof(tmp.name));
    tmp.baselen = (size_t)(COM_FileExtension(tmp.name) - tmp.name);
    if (tmp.baselen < 1 || tmp.name[tmp.baselen] != '.') {
        return false;
    }
    tmp.type = image->type;
    tmp.flags = image->flags;

    imageformat_t fmt;
    for (fmt = 0; fmt < IM_MAX; fmt++) {
        if (!Q_stricmp(tmp.name + tmp.baselen + 1, img_loaders[fmt].ext))
            break;
    }
    byte *pic = NULL;
    int ret = load_image_data(&tmp, fmt, false, &pic, false);
    if (ret < 0 || !pic || tmp.upload_width <= 0 || tmp.upload_height <= 0) {
        Z_Free(pic);
        return false;
    }

    const size_t bytes = (size_t)tmp.upload_width * (size_t)tmp.upload_height * 4u;
    byte *copy = (byte *)malloc(bytes);
    if (!copy) {
        Z_Free(pic);
        return false;
    }
    memcpy(copy, pic, bytes);
    Z_Free(pic);

    *out_w = tmp.upload_width;
    *out_h = tmp.upload_height;
    *out_rgba = copy;
    return true;
}

typedef struct {
    char                 name[MAX_QPATH];
    size_t               baselen;
    imagetype_t          type;
    imageflags_t         flags;
    imageformat_t        orig_fmt;
    bool                 override_allowed;
    bool                 want_glow;
    uint16_t             width;
    uint16_t             height;
    uint16_t             upload_width;
    uint16_t             upload_height;
    imageflags_t         loaded_flags;
    imageformat_t        loaded_fmt;
    byte                *rgba;
    r_compressed_image_t cimg;
    bool                 ok;
    /* Parallel glowmap companion */
    char                 glow_name[MAX_QPATH];
    uint16_t             glow_width;
    uint16_t             glow_height;
    byte                *glow_rgba;
    bool                 glow_ok;
    bool                 glow_missing;
} img_prefetch_item_t;

typedef struct {
    img_prefetch_item_t *items;
    bool                 override_glow[IT_MAX];
    bool                 has_mod;
} img_prefetch_ctx_t;

static bool img_prefetch_decode_pcx_malloc(const byte *rawdata, size_t rawlen,
                                           imagetype_t type,
                                           int *out_w, int *out_h,
                                           byte **out_rgba,
                                           imageflags_t *out_flags)
{
    if (rawlen < sizeof(dpcx_t))
        return false;

    const dpcx_t *pcx = (const dpcx_t *)rawdata;
    if (pcx->manufacturer != 10 || pcx->version != 5 ||
        pcx->encoding != 1 || pcx->bits_per_pixel != 8)
        return false;

    int w = (LittleShort(pcx->xmax) - LittleShort(pcx->xmin)) + 1;
    int h = (LittleShort(pcx->ymax) - LittleShort(pcx->ymin)) + 1;
    if (check_image_size((uint32_t)w, (uint32_t)h))
        return false;

    if (pcx->color_planes != 1 && pcx->color_planes != 3)
        return false;

    int bytes_per_line = LittleShort(pcx->bytes_per_line);
    if (bytes_per_line < w)
        return false;

    int bytes_per_scanline = bytes_per_line * pcx->color_planes;
    bool is_pal = (pcx->color_planes == 1);
    byte *pixels = malloc((size_t)w * (size_t)h * (is_pal ? 1u : 4u));
    byte *scanline = malloc((size_t)bytes_per_scanline);
    if (!pixels || !scanline) {
        free(pixels);
        free(scanline);
        return false;
    }

    sizebuf_t s;
    SZ_InitRead(&s, rawdata, rawlen);
    s.readcount = offsetof(dpcx_t, data);

    byte *out = pixels;
    int ret = Q_ERR_SUCCESS;
    for (int y = 0; y < h; y++) {
        ret = uncompress_pcx(&s, bytes_per_scanline, scanline);
        if (ret < 0)
            break;
        if (is_pal) {
            memcpy(out, scanline, (size_t)w);
            out += w;
        } else {
            for (int x = 0; x < w; x++, out += 4) {
                out[0] = scanline[x];
                out[1] = scanline[x + bytes_per_line];
                out[2] = scanline[x + bytes_per_line * 2];
                out[3] = 255;
            }
        }
    }
    free(scanline);
    if (ret < 0) {
        free(pixels);
        return false;
    }

    if (is_pal) {
        if (type == IT_SKIN)
            IMG_FloodFill(pixels, w, h);
        byte *rgba = malloc((size_t)w * (size_t)h * 4u);
        if (!rgba) {
            free(pixels);
            return false;
        }
        imageflags_t fl = IMG_Unpack8((uint32_t *)rgba, pixels, w, h);
        free(pixels);
        *out_rgba = rgba;
        *out_flags = fl;
    } else {
        *out_rgba = pixels;
        *out_flags = IF_OPAQUE;
    }

    *out_w = w;
    *out_h = h;
    return true;
}

static bool img_prefetch_try_fmt(img_prefetch_item_t *it, imageformat_t fmt,
                                 unsigned fs_flags)
{
    char candidate[MAX_QPATH];
    size_t extlen = strlen(img_loaders[fmt].ext);
    if (it->baselen + 1u + extlen >= sizeof(candidate))
        return false;
    memcpy(candidate, it->name, it->baselen + 1u);
    memcpy(candidate + it->baselen + 1u, img_loaders[fmt].ext, extlen + 1u);

    byte *raw = NULL;
    size_t rawlen = 0;
    if (FS_LoadFileMallocParallelEx(candidate, fs_flags, &raw, &rawlen) < 0 || !raw)
        return false;

    const bool allow_compressed = !(it->flags & (IF_CUBEMAP | IF_CLASSIC_SKY));
    if (allow_compressed && (fmt == IM_DDS || fmt == IM_KTX2)) {
        r_compressed_image_t cimg;
        memset(&cimg, 0, sizeof(cimg));
        int pret = (fmt == IM_DDS)
            ? R_ParseDDS(raw, rawlen, &cimg, malloc, free)
            : R_ParseKTX2(raw, rawlen, &cimg, malloc, free);
        if (pret == Q_ERR_SUCCESS && R_CompressedFormat_IsBC(cimg.format) &&
            !check_image_size(cimg.width, cimg.height)) {
            free(raw);
            it->cimg = cimg;
            it->width = it->upload_width = (uint16_t)cimg.width;
            it->height = it->upload_height = (uint16_t)cimg.height;
            it->loaded_flags = cimg.has_alpha ? IF_TRANSPARENT : IF_OPAQUE;
            it->loaded_fmt = fmt;
            Q_strlcpy(it->name, candidate, sizeof(it->name));
            return true;
        }
        R_FreeCompressedImage(&cimg, free);
    }

    if (fmt == IM_WAL) {
        if (rawlen >= sizeof(miptex_t)) {
            const miptex_t *mt = (const miptex_t *)raw;
            uint32_t w = LittleLong(mt->width);
            uint32_t h = LittleLong(mt->height);
            uint32_t ofs = LittleLong(mt->offsets[0]);
            if (!check_image_size(w, h)) {
                size_t npix = (size_t)w * (size_t)h;
                if (ofs <= rawlen && npix <= rawlen - ofs) {
                    byte *rgba = malloc(npix * 4u);
                    if (rgba) {
                        const byte *src = raw + ofs;
                        uint32_t *dst = (uint32_t *)rgba;
                        for (size_t k = 0; k < npix; ++k) {
                            dst[k] = d_8to24table[src[k]];
                        }
                        free(raw);
                        it->rgba = rgba;
                        it->width = it->upload_width = (uint16_t)w;
                        it->height = it->upload_height = (uint16_t)h;
                        it->loaded_flags = IF_PALETTED | IF_OPAQUE;
                        it->loaded_fmt = IM_WAL;
                        Q_strlcpy(it->name, candidate, sizeof(it->name));
                        return true;
                    }
                }
            }
        }
        free(raw);
        return false;
    }

    if (fmt == IM_PCX) {
        int w = 0, h = 0;
        byte *rgba = NULL;
        imageflags_t fl = IF_NONE;
        bool ok = img_prefetch_decode_pcx_malloc(raw, rawlen, it->type, &w, &h, &rgba, &fl);
        free(raw);
        if (!ok || !rgba) {
            free(rgba);
            return false;
        }
        it->rgba = rgba;
        it->width = it->upload_width = (uint16_t)w;
        it->height = it->upload_height = (uint16_t)h;
        it->loaded_flags = fl;
        it->loaded_fmt = IM_PCX;
        Q_strlcpy(it->name, candidate, sizeof(it->name));
        return true;
    }

    int w = 0, h = 0;
    byte *rgba = NULL;
    bool has_alpha = false;
    char ext_dot[16];
    Q_snprintf(ext_dot, sizeof(ext_dot), ".%s", img_loaders[fmt].ext);
    bool ok = R_ImageCodec_DecodeMemoryMalloc(raw, rawlen, ext_dot,
                                              &w, &h, &rgba, &has_alpha);
    free(raw);
    if (!ok || !rgba || check_image_size((uint32_t)w, (uint32_t)h)) {
        free(rgba);
        return false;
    }
    it->rgba = rgba;
    it->width = it->upload_width = (uint16_t)w;
    it->height = it->upload_height = (uint16_t)h;
    it->loaded_flags = has_alpha ? IF_TRANSPARENT : IF_OPAQUE;
    it->loaded_fmt = fmt;
    Q_strlcpy(it->name, candidate, sizeof(it->name));
    return true;
}

static bool img_prefetch_try_glow_fmt(img_prefetch_item_t *it, const char *glow_stem,
                                      imageformat_t fmt, unsigned fs_flags)
{
    char candidate[MAX_QPATH];
    if (Q_concat(candidate, sizeof(candidate), glow_stem, ".", img_loaders[fmt].ext) >= sizeof(candidate))
        return false;

    byte *raw = NULL;
    size_t rawlen = 0;
    if (FS_LoadFileMallocParallelEx(candidate, fs_flags, &raw, &rawlen) < 0 || !raw)
        return false;

    int w = 0, h = 0;
    byte *rgba = NULL;
    bool ok = false;
    if (fmt == IM_PCX) {
        imageflags_t fl = IF_NONE;
        ok = img_prefetch_decode_pcx_malloc(raw, rawlen, it->type, &w, &h, &rgba, &fl);
    } else {
        bool has_alpha = false;
        char ext_dot[16];
        Q_snprintf(ext_dot, sizeof(ext_dot), ".%s", img_loaders[fmt].ext);
        ok = R_ImageCodec_DecodeMemoryMalloc(raw, rawlen, ext_dot, &w, &h, &rgba, &has_alpha);
    }
    free(raw);
    if (!ok || !rgba || check_image_size((uint32_t)w, (uint32_t)h)) {
        free(rgba);
        return false;
    }

    if (it->type == IT_SKIN) {
        size_t npix = (size_t)w * (size_t)h;
        byte *dst = rgba;
        for (size_t k = 0; k < npix; k++, dst += 4) {
            float alpha = dst[3] * (1.0f / 255.0f);
            dst[0] = (byte)(dst[0] * alpha);
            dst[1] = (byte)(dst[1] * alpha);
            dst[2] = (byte)(dst[2] * alpha);
        }
    }

    it->glow_rgba = rgba;
    it->glow_width = (uint16_t)w;
    it->glow_height = (uint16_t)h;
    it->glow_ok = true;
    return true;
}

static void img_prefetch_worker_fn(void *user, uint32_t begin, uint32_t end,
                                   job_exec_ctx_t *ctx)
{
    img_prefetch_ctx_t *p = (img_prefetch_ctx_t *)user;
    (void)ctx;
    const unsigned path_passes[2] = {
        p->has_mod ? FS_PATH_GAME : 0u,
        FS_PATH_BASE
    };
    const int num_passes = p->has_mod ? 2 : 1;
    for (uint32_t i = begin; i < end; ++i) {
        img_prefetch_item_t *it = &p->items[i];
        bool found = false;
        unsigned found_pflag = 0u;
        uint32_t found_stem_exts = UINT32_MAX;
        char stem_buf[MAX_QPATH];
        if (it->baselen < sizeof(stem_buf)) {
            memcpy(stem_buf, it->name, it->baselen);
            stem_buf[it->baselen] = '\0';
        } else {
            stem_buf[0] = '\0';
        }
        const imageformat_t orig_fmt = it->orig_fmt;
        const bool keep_ext = (it->flags & IF_KEEP_EXTENSION) != 0;
        const bool orig_is_pal = (orig_fmt == IM_PCX || orig_fmt == IM_WAL);
        for (int pass = 0; pass < num_passes && !found; ++pass) {
            unsigned pflag = path_passes[pass];
            uint32_t stem_exts = stem_buf[0] ? FS_QueryStemExts(stem_buf, pflag) : UINT32_MAX;
            if (stem_exts == FS_EXT_BIT_NONE) {
                continue;
            }
            if (!it->override_allowed && orig_fmt < IM_MAX &&
                (stem_exts & img_loaders[orig_fmt].ext_bit)) {
                found = img_prefetch_try_fmt(it, orig_fmt, pflag);
            }
            if (!found && !keep_ext) {
                for (int k = 0; k < img_total; ++k) {
                    imageformat_t sf = img_search[k];
                    if (sf == orig_fmt && !it->override_allowed) {
                        continue;
                    }
                    if (!(stem_exts & img_loaders[sf].ext_bit)) {
                        continue;
                    }
                    if (img_prefetch_try_fmt(it, sf, pflag)) {
                        found = true;
                        break;
                    }
                }
            }
            if (!found && it->override_allowed && orig_fmt < IM_MAX &&
                (stem_exts & img_loaders[orig_fmt].ext_bit)) {
                found = img_prefetch_try_fmt(it, orig_fmt, pflag);
            }
            if (found) {
                found_pflag = pflag;
                found_stem_exts = stem_exts;
            }
        }
        if (found && orig_is_pal && it->loaded_fmt > IM_WAL) {
            /* Recover original .wal / .pcx logical dimensions */
            uint32_t dim_exts = found_stem_exts;
            if (found_pflag != FS_PATH_BASE && stem_buf[0]) {
                dim_exts |= FS_QueryStemExts(stem_buf, FS_PATH_BASE);
            }
            char orig_path[MAX_QPATH];
            if ((dim_exts & img_loaders[orig_fmt].ext_bit) &&
                Q_concat(orig_path, sizeof(orig_path), stem_buf, ".", img_loaders[orig_fmt].ext) < sizeof(orig_path)) {
                byte *obuf = NULL;
                size_t olen = 0;
                int oret = FS_LoadFileMallocParallelEx(orig_path, found_pflag, &obuf, &olen);
                if ((oret < 0 || !obuf) && found_pflag != 0u) {
                    oret = FS_LoadFileMallocParallel(orig_path, &obuf, &olen);
                }
                if (oret >= 0 && obuf) {
                    if (orig_fmt == IM_WAL && olen >= sizeof(miptex_t)) {
                        const miptex_t *mt = (const miptex_t *)obuf;
                        uint32_t w = LittleLong(mt->width);
                        uint32_t h = LittleLong(mt->height);
                        if (!check_image_size(w, h)) {
                            it->width = (uint16_t)w;
                            it->height = (uint16_t)h;
                        }
                    } else if (orig_fmt == IM_PCX && olen >= sizeof(dpcx_t)) {
                        const dpcx_t *pcx = (const dpcx_t *)obuf;
                        if (pcx->manufacturer == 10 && pcx->version == 5) {
                            uint32_t w = (uint32_t)((LittleShort(pcx->xmax) - LittleShort(pcx->xmin)) + 1);
                            uint32_t h = (uint32_t)((LittleShort(pcx->ymax) - LittleShort(pcx->ymin)) + 1);
                            if (!check_image_size(w, h)) {
                                it->width = (uint16_t)w;
                                it->height = (uint16_t)h;
                            }
                        }
                    }
                    free(obuf);
                }
            }
        }
        if (found && it->want_glow && stem_buf[0]) {
            char glow_stem[MAX_QPATH];
            if (Q_concat(glow_stem, sizeof(glow_stem), stem_buf, "_glow") < sizeof(glow_stem) &&
                Q_concat(it->glow_name, sizeof(it->glow_name), glow_stem, ".pcx") < sizeof(it->glow_name)) {
                const bool ov_glow = p->override_glow[it->type];
                bool glow_found = false;
                for (int pass = 0; pass < num_passes && !glow_found; ++pass) {
                    unsigned pflag = path_passes[pass];
                    uint32_t gexts = FS_QueryStemExts(glow_stem, pflag);
                    if (gexts == FS_EXT_BIT_NONE) {
                        continue;
                    }
                    if (ov_glow) {
                        for (int k = 0; k < img_total; ++k) {
                            imageformat_t gf = img_search[k];
                            if (!(gexts & img_loaders[gf].ext_bit)) {
                                continue;
                            }
                            if (img_prefetch_try_glow_fmt(it, glow_stem, gf, pflag)) {
                                glow_found = true;
                                break;
                            }
                        }
                    }
                    if (!glow_found && (gexts & img_loaders[IM_PCX].ext_bit)) {
                        glow_found = img_prefetch_try_glow_fmt(it, glow_stem, IM_PCX, pflag);
                    }
                }
                if (!glow_found) {
                    it->glow_missing = true;
                }
            }
        }
        it->ok = found;
    }
}

static size_t gl_format_register_image_path(char *fullname, size_t cap,
                                            const char *name, imagetype_t type)
{
    size_t len;
    if (type == IT_SKIN || type == IT_SPRITE || type == IT_WALL) {
        len = FS_NormalizePathBuffer(fullname, name, cap);
    } else if (*name == '/' || *name == '\\') {
        len = FS_NormalizePathBuffer(fullname, name + 1, cap);
        if (type == IT_PIC && len < cap) {
            len = COM_DefaultExtension(fullname, Com_GameIsHeretic2() ? ".m8" : ".pcx", cap);
        }
    } else if (type == IT_FONT && (strchr(name, '/') || strchr(name, '\\'))) {
        if (Com_GameIsHeretic2() &&
            Q_strncasecmp(name, "pics/", 5) != 0 &&
            Q_strncasecmp(name, "fonts/", 6) != 0) {
            len = Q_concat(fullname, cap, "pics/", name);
            if (len < cap) {
                FS_NormalizePath(fullname);
                len = COM_DefaultExtension(fullname, ".m32", cap);
            }
        } else {
            len = FS_NormalizePathBuffer(fullname, name, cap);
            if (Com_GameIsHeretic2() && len < cap) {
                len = COM_DefaultExtension(fullname, ".m32", cap);
            } else if (Com_GameIsAnachronox() && len < cap) {
                len = COM_DefaultExtension(fullname, ".tga", cap);
            }
        }
    } else if (Com_GameIsAnachronox() && (type == IT_PIC || type == IT_FONT)) {
        if (!Q_stricmp(name, "conchars") || !Q_stricmp(name, "conchars.pcx")) {
            len = Q_strlcpy(fullname, "graphics/fonts/conchars.pcx", cap);
        } else if (!Q_stricmpn(name, "graphics/", 9) || !Q_stricmpn(name, "pics/", 5) ||
                   !Q_stricmpn(name, "textures/", 9) || !Q_stricmpn(name, "models/", 7)) {
            len = FS_NormalizePathBuffer(fullname, name, cap);
            if (len < cap)
                len = COM_DefaultExtension(fullname, ".tga", cap);
        } else {
            len = Q_concat(fullname, cap, "graphics/", name);
            if (len < cap) {
                FS_NormalizePath(fullname);
                len = COM_DefaultExtension(fullname, ".tga", cap);
            }
        }
    } else {
        len = Q_concat(fullname, cap, "pics/", name);
        if (len < cap) {
            FS_NormalizePath(fullname);
            len = COM_DefaultExtension(fullname, Com_GameIsHeretic2() ? ".m8" : ".pcx", cap);
        }
    }
    return len;
}

static void img_prefetch_batch_internal(const char *const *paths,
                                        const imagetype_t *types_arr,
                                        imagetype_t default_type,
                                        const imageflags_t *flags_arr,
                                        uint32_t count)
{
    extern cvar_t *gl_shaders;
    if (!paths || count < 2u || !r_numImages || !FS_ParallelIoEnabled() || !Jobs_IsThreaded() ||
        Com_GameIsPaintball2() || Com_GameIsSiN() || Com_GameIsHeretic2() ||
        Com_GameIsDaikatana() || Com_GameIsAnachronox() || Com_GameIsSoF() ||
        Com_GameIsKingpin()) {
        return;
    }

    FS_RefreshDirtyDirIndices();

    img_prefetch_item_t *items = calloc(count, sizeof(*items));
    if (!items)
        return;

    const bool glow_enabled = (r_glowmaps && r_glowmaps->integer &&
                               gl_shaders && gl_shaders->integer);

    uint32_t unique = 0;
    int32_t prefetch_head[RIMAGES_HASH];
    int32_t *prefetch_next = malloc(sizeof(int32_t) * count);
    if (prefetch_next)
        memset(prefetch_head, -1, sizeof(prefetch_head));
    for (uint32_t i = 0; i < count; ++i) {
        if (!paths[i] || !*paths[i])
            continue;
        imagetype_t type = types_arr ? types_arr[i] : default_type;
        if (type == IT_SKY)
            continue;
        imageflags_t fl = flags_arr ? flags_arr[i] : IF_NONE;
        if (fl & IF_SPECIAL)
            continue;
        char norm[MAX_QPATH];
        size_t len = gl_format_register_image_path(norm, sizeof(norm), paths[i], type);
        if (len == 0 || len >= sizeof(norm))
            continue;
        if (img_path_has_invalid_chars(norm, len))
            continue;
        size_t baselen = (size_t)(COM_FileExtension(norm) - norm);
        if (baselen < 1 || norm[baselen] != '.')
            continue;
        unsigned hash = FS_HashPathLen(norm, baselen, RIMAGES_HASH);
        if (lookup_image(norm, type, hash, baselen) != NULL)
            continue;
        bool dup = false;
        if (prefetch_next) {
            for (int32_t k = prefetch_head[hash]; k >= 0; k = prefetch_next[k]) {
                if (items[k].type == type && items[k].baselen == baselen &&
                    !FS_pathcmpn(items[k].name, norm, baselen)) {
                    dup = true;
                    break;
                }
            }
        } else {
            for (uint32_t k = 0; k < unique; ++k) {
                if (items[k].type == type && items[k].baselen == baselen &&
                    !FS_pathcmpn(items[k].name, norm, baselen)) {
                    dup = true;
                    break;
                }
            }
        }
        if (dup)
            continue;
        imageformat_t orig_fmt = IM_MAX;
        for (imageformat_t f = 0; f < IM_MAX; f++) {
            if (!Q_stricmp(norm + baselen + 1, img_loaders[f].ext)) {
                orig_fmt = f;
                break;
            }
        }
        /* Only prefetch standard supported formats (skip SWL/M8/M32/BMP/LMP) */
        if (orig_fmt < IM_MAX &&
            orig_fmt != IM_PCX && orig_fmt != IM_WAL &&
            orig_fmt != IM_TGA && orig_fmt != IM_JPG &&
            orig_fmt != IM_PNG && orig_fmt != IM_DDS && orig_fmt != IM_KTX2) {
            continue;
        }
        memcpy(items[unique].name, norm, len + 1u);
        items[unique].baselen = baselen;
        items[unique].type = type;
        items[unique].flags = fl;
        items[unique].orig_fmt = orig_fmt;
        items[unique].override_allowed = (orig_fmt < IM_MAX) ? need_override_image(type, orig_fmt) : true;
        items[unique].want_glow = glow_enabled && (type == IT_WALL || type == IT_SKIN);
        if (prefetch_next) {
            prefetch_next[unique] = prefetch_head[hash];
            prefetch_head[hash] = (int32_t)unique;
        }
        unique++;
    }
    free(prefetch_next);

    if (unique >= 2u) {
        uint64_t t_dec = R_LoadPerf_BeginStage();
        img_prefetch_ctx_t pctx;
        memset(&pctx, 0, sizeof(pctx));
        pctx.items = items;
        pctx.has_mod = fs_game && fs_game->string[0] != '\0';
        for (int t = 0; t < IT_MAX; t++) {
            pctx.override_glow[t] = need_override_image((imagetype_t)t, IM_PCX);
        }
        Jobs_ParallelFor("gl_img_prefetch", unique, 2u, JOB_PRIORITY_HIGH,
                         img_prefetch_worker_fn, &pctx, NULL);
        R_LoadPerf_RecordParallelJob();
        R_LoadPerf_EndStage(LOAD_STAGE_IMAGE_DECODE, t_dec);

        const uint64_t cur_fs_gen = R_TexLru_GetFsGeneration();
        for (uint32_t i = 0; i < unique; ++i) {
            img_prefetch_item_t *it = &items[i];
            if (!it->ok) {
                R_FreeCompressedImage(&it->cimg, free);
                free(it->rgba);
                free(it->glow_rgba);
                continue;
            }
            unsigned hash = FS_HashPathLen(it->name, it->baselen, RIMAGES_HASH);
            if (lookup_image(it->name, it->type, hash, it->baselen) != NULL) {
                R_FreeCompressedImage(&it->cimg, free);
                free(it->rgba);
                free(it->glow_rgba);
                continue;
            }
            image_t *image = alloc_image();
            if (!image) {
                R_FreeCompressedImage(&it->cimg, free);
                free(it->rgba);
                free(it->glow_rgba);
                continue;
            }
            R_LoadPerf_RecordLruHit(false);
            Q_strlcpy(image->name, it->name, sizeof(image->name));
            image->baselen = it->baselen;
            image->type = it->type;
            image->flags = it->flags | it->loaded_flags;
            image->width = it->width;
            image->height = it->height;
            image->upload_width = it->upload_width;
            image->upload_height = it->upload_height;
            image->aspect = (float)image->upload_width / (float)max((int)image->upload_height, 1);
            image->registration_sequence = r_registration_sequence;
            image->fs_generation = cur_fs_gen;
            List_Append(&r_imageHash[hash], &image->entry);

            uint64_t t_up = R_LoadPerf_BeginStage();
            if (it->glow_ok && it->glow_rgba) {
                image_t temporary = {
                    .type = it->type,
                    .flags = IF_TURBULENT,
                    .width = it->glow_width,
                    .height = it->glow_height,
                    .upload_width = it->glow_width,
                    .upload_height = it->glow_height,
                };
                Q_strlcpy(temporary.name, it->glow_name, sizeof(temporary.name));
                IMG_Load(&temporary, it->glow_rgba);
                image->texnum2 = temporary.texnum;
                free(it->glow_rgba);
                it->glow_rgba = NULL;
            } else {
                free(it->glow_rgba);
                it->glow_rgba = NULL;
                if (it->glow_missing && it->glow_name[0]) {
                    gl_glow_miss_record(it->glow_name, it->type);
                } else if (glow_enabled && (it->type == IT_WALL || it->type == IT_SKIN)) {
                    check_for_glow_map(image);
                }
            }

            const bool pbr_want = R_Material_IsActive() &&
                                  (it->type == IT_WALL || it->type == IT_SKIN);
            if (it->cimg.data) {
                if (IMG_LoadCompressed(image, &it->cimg)) {
                    R_LoadPerf_RecordBcnUpload();
                    if (it->loaded_fmt == IM_KTX2)
                        R_LoadPerf_RecordKtx2Load();
                } else {
                    byte *fallback_rgba = NULL;
                    bool has_alpha = false;
                    if (R_DecodeCompressedToRGBA(&it->cimg, &fallback_rgba, &has_alpha, malloc) == Q_ERR_SUCCESS &&
                        fallback_rgba) {
                        image->flags = (image->flags & ~(IF_OPAQUE | IF_TRANSPARENT)) |
                                       (has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
                        if (pbr_want && image->upload_width > 0 && image->upload_height > 0) {
                            GL_PBR_EnsureImage(image, fallback_rgba,
                                               image->upload_width, image->upload_height, 0, 0);
                        }
                        IMG_Load(image, fallback_rgba);
                        free(fallback_rgba);
                    } else {
                        if (image->texnum2)
                            IMG_Unload(image);
                        List_Remove(&image->entry);
                        memset(image, 0, sizeof(*image));
                    }
                }
                R_FreeCompressedImage(&it->cimg, free);
            } else if (it->rgba) {
                if (it->loaded_fmt == IM_KTX2)
                    R_LoadPerf_RecordKtx2Load();
                if (pbr_want && image->upload_width > 0 && image->upload_height > 0) {
                    GL_PBR_EnsureImage(image, it->rgba,
                                       image->upload_width, image->upload_height, 0, 0);
                }
                IMG_Load(image, it->rgba);
                free(it->rgba);
            }
            R_LoadPerf_EndStage(LOAD_STAGE_GPU_UPLOAD, t_up);
        }
    }

    free(items);
}

void IMG_PrefetchWalls(const char *const *paths, const imageflags_t *flags_arr,
                       uint32_t count)
{
    img_prefetch_batch_internal(paths, NULL, IT_WALL, flags_arr, count);
}

void GL_R_PrefetchImages(const char *const *names, const imagetype_t *types,
                         const imageflags_t *flags, int count)
{
    if (!names || count < 2)
        return;
    img_prefetch_batch_internal(names, types, IT_PIC, flags, (uint32_t)count);
}

/*
===============
IMG_ForHandle
===============
*/
image_t *IMG_ForHandle(qhandle_t h)
{
    Q_assert(h >= 0 && h < r_numImages);
    return &r_images[h];
}

/*
===============
R_RegisterImage
===============
*/
qhandle_t GL_R_RegisterImage(const char *name, imagetype_t type, imageflags_t flags)
{
    image_t     *image;
    char        fullname[MAX_QPATH];
    size_t      len;

    Q_assert(name);

    // empty names are legal, silently ignore them
    if (!*name)
        return 0;

    // no images = not initialized
    if (!r_numImages)
        return 0;

    if (type == IT_SKIN || type == IT_SPRITE) {
        len = FS_NormalizePathBuffer(fullname, name, sizeof(fullname));
    } else if (*name == '/' || *name == '\\') {
        len = FS_NormalizePathBuffer(fullname, name + 1, sizeof(fullname));
        if (type == IT_PIC && len < sizeof(fullname)) {
            len = COM_DefaultExtension(fullname, Com_GameIsHeretic2() ? ".m8" : ".pcx", sizeof(fullname));
        }
    } else if (type == IT_FONT && (strchr(name, '/') || strchr(name, '\\'))) {
        if (Com_GameIsHeretic2() &&
            Q_strncasecmp(name, "pics/", 5) != 0 &&
            Q_strncasecmp(name, "fonts/", 6) != 0) {
            len = Q_concat(fullname, sizeof(fullname), "pics/", name);
            if (len < sizeof(fullname)) {
                FS_NormalizePath(fullname);
                len = COM_DefaultExtension(fullname, ".m32", sizeof(fullname));
            }
        } else {
            len = FS_NormalizePathBuffer(fullname, name, sizeof(fullname));
            if (Com_GameIsHeretic2() && len < sizeof(fullname)) {
                len = COM_DefaultExtension(fullname, ".m32", sizeof(fullname));
            } else if (Com_GameIsAnachronox() && len < sizeof(fullname)) {
                len = COM_DefaultExtension(fullname, ".tga", sizeof(fullname));
            }
        }
    } else if (Com_GameIsAnachronox() && (type == IT_PIC || type == IT_FONT)) {
        if (!Q_stricmp(name, "conchars") || !Q_stricmp(name, "conchars.pcx")) {
            len = Q_strlcpy(fullname, "graphics/fonts/conchars.pcx", sizeof(fullname));
        } else if (!Q_stricmpn(name, "graphics/", 9) || !Q_stricmpn(name, "pics/", 5) ||
                   !Q_stricmpn(name, "textures/", 9) || !Q_stricmpn(name, "models/", 7)) {
            len = FS_NormalizePathBuffer(fullname, name, sizeof(fullname));
            if (len < sizeof(fullname))
                len = COM_DefaultExtension(fullname, ".tga", sizeof(fullname));
        } else {
            len = Q_concat(fullname, sizeof(fullname), "graphics/", name);
            if (len < sizeof(fullname)) {
                FS_NormalizePath(fullname);
                len = COM_DefaultExtension(fullname, ".tga", sizeof(fullname));
            }
        }
    } else {
        len = Q_concat(fullname, sizeof(fullname), "pics/", name);
        if (len < sizeof(fullname)) {
            FS_NormalizePath(fullname);
            len = COM_DefaultExtension(fullname, Com_GameIsHeretic2() ? ".m8" : ".pcx", sizeof(fullname));
        }
    }

    if (len >= sizeof(fullname)) {
        print_error(fullname, flags, Q_ERR(ENAMETOOLONG));
        return 0;
    }

    if ((image = find_or_load_image(fullname, len, type, flags)))
        return image - r_images;

    return 0;
}

qhandle_t GL_R_RegisterRawImage(const char *name, int width, int height, byte *pic,
                             imagetype_t type, imageflags_t flags)
{
    image_t *image;
    unsigned hash;
    size_t len;
    size_t size;
    byte *copy;

    if (!name || !*name || !pic || width <= 0 || height <= 0) {
        return 0;
    }

    len = strlen(name);
    if (len >= sizeof(image->name)) {
        return 0;
    }
    hash = FS_HashPathLen(name, len, RIMAGES_HASH);

    if ((image = lookup_image(name, type, hash, len)) != NULL) {
        image->flags |= flags & IF_PERMANENT;
        image->registration_sequence = r_registration_sequence;
        return image - r_images;
    }

    image = alloc_image();
    if (!image) {
        return 0;
    }

    size = (size_t)width * (size_t)height * 4;
    copy = Z_TagMalloc(size, TAG_RENDERER);
    memcpy(copy, pic, size);

    memcpy(image->name, name, len + 1);
    image->baselen = len;
    image->type = type;
    image->flags = flags;
    image->registration_sequence = r_registration_sequence;
    image->last_modified = 0;
    image->width = width;
    image->height = height;
    image->upload_width = width;
    image->upload_height = height;
    image->aspect = (float)width / (float)height;

    List_Append(&r_imageHash[hash], &image->entry);

    if (type == IT_SKY && (flags & IF_CLASSIC_SKY) && height >= 2) {
        // Classic two-layer scrolling sky: top half (alpha) + bottom half (solid)
        image->height /= 2;
        image->upload_height /= 2;
        IMG_Load(image, copy + ((size_t)image->width * (size_t)image->height * 4));

        image_t temporary = {
            .type = type,
            .flags = flags,
            .width = image->width,
            .height = image->height,
            .upload_width = image->upload_width,
            .upload_height = image->upload_height
        };
        IMG_Load(&temporary, copy);
        image->texnum2 = temporary.texnum;
    } else {
        IMG_Load(image, copy);
        if ((type == IT_WALL || type == IT_SKIN) &&
            !(name[0] == '*' && name[1] == '*') && R_Material_IsActive()) {
            /* Pass the unmodified caller pic rather than copy, which IMG_Load
             * may have modified in-place during mipmap generation. */
            GL_PBR_EnsureImage(image, pic, width, height, 0, 0);
        }
    }
    Z_Free(copy);

    return image - r_images;
}

void GL_R_AttachRawGlowmap(image_t *base, int width, int height, const byte *glow_rgba)
{
    extern cvar_t *gl_shaders;
    if (!base || !glow_rgba || width <= 0 || height <= 0 || !r_glowmaps || !r_glowmaps->integer) {
        return;
    }
    if (!gl_shaders || !gl_shaders->integer) {
        return;
    }
    if (base->texnum2) {
        return;
    }

    size_t size = (size_t)width * (size_t)height * 4;
    byte *copy = Z_TagMalloc(size, TAG_RENDERER);
    memcpy(copy, glow_rgba, size);

    image_t temporary = {
        .type = base->type,
        .flags = (base->flags & IF_REPEAT) | IF_TURBULENT,
        .width = (uint16_t)width,
        .height = (uint16_t)height,
        .upload_width = (uint16_t)width,
        .upload_height = (uint16_t)height
    };
    IMG_Load(&temporary, copy);
    base->texnum2 = temporary.texnum;
    Z_Free(copy);
}

void GL_R_AttachGlowmapFile(image_t *base, const char *path)
{
    extern cvar_t *gl_shaders;
    if (!base || !path || !path[0] || !r_glowmaps || !r_glowmaps->integer) {
        return;
    }
    if (!gl_shaders || !gl_shaders->integer) {
        return;
    }
    if (base->texnum2) {
        return;
    }

    char normalized[MAX_QPATH];
    size_t len = FS_NormalizePathBuffer(normalized, path, sizeof(normalized));
    if (len == 0 || len >= sizeof(normalized)) {
        return;
    }

    const char *ext = COM_FileExtension(normalized);
    if (!ext || ext[0] != '.' || !ext[1]) {
        return;
    }

    imageformat_t fmt = IM_MAX;
    for (int i = 0; i < IM_MAX; i++) {
        if (!Q_stricmp(ext + 1, img_loaders[i].ext)) {
            fmt = (imageformat_t)i;
            break;
        }
    }
    if (fmt == IM_MAX) {
        return;
    }

    image_t temporary = {
        .type = base->type,
        .flags = (base->flags & IF_REPEAT) | IF_TURBULENT | IF_KEEP_EXTENSION | IF_OPTIONAL,
        .baselen = (uint8_t)(ext - normalized),
    };
    Q_strlcpy(temporary.name, normalized, sizeof(temporary.name));

    byte *glow_pic = NULL;
    if (try_image_format(fmt, &temporary, &glow_pic, 0) < 0 || !glow_pic) {
        return;
    }

    IMG_Load(&temporary, glow_pic);
    base->texnum2 = temporary.texnum;
    Z_Free(glow_pic);
}

void GL_R_UnregisterImage(qhandle_t handle)
{
    if (handle < R_NUM_AUTO_IMG || handle >= r_numImages)
        return;

    image_t *image = r_images + handle;

    if (image->name[0]) {
        IMG_DrainMipStreaming();
        MOD_EvictUnusedReferencingImage(image);
        List_Remove(&image->entry);
        IMG_Unload(image);
        memset(image, 0, sizeof(*image));
        if ((int)handle < r_image_free_hint)
            r_image_free_hint = (int)handle;
    }
}

/*
=============
R_GetPicSize
=============
*/
bool GL_R_GetPicSize(int *w, int *h, qhandle_t pic)
{
    const image_t *image = IMG_ForHandle(pic);

    if (w)
        *w = image->width;
    if (h)
        *h = image->height;

    return image->flags & IF_TRANSPARENT;
}

/*
================
IMG_FreeUnused

Any image that was not touched on this registration sequence
will be freed.
================
*/
void IMG_FreeUnused(void)
{
    image_t *image;
    int i, count = 0;
    const uint64_t cur_fs_gen = R_TexLru_GetFsGeneration();

    IMG_DrainMipStreaming();

    uint64_t lru_budget = 0;
    if (r_texture_lru_mb) {
        if (r_texture_lru_mb->integer < 0) {
            const r_hw_caps_t *caps = R_GetActiveHwCaps();
            uint32_t vram_mib = caps ? caps->info.dedicated_vram_mib : 0u;
            lru_budget = R_TexLru_DefaultBudgetBytes(sizeof(void *) == 8, vram_mib);
        } else if (r_texture_lru_mb->integer > 0) {
            lru_budget = (uint64_t)r_texture_lru_mb->integer * 1024ULL * 1024ULL;
        }
    }

    r_lru_candidate_t *cands = NULL;
    uint32_t cand_count = 0;
    if (lru_budget > 0 && r_numImages > R_NUM_AUTO_IMG) {
        cands = malloc((size_t)(r_numImages - R_NUM_AUTO_IMG) * sizeof(*cands));
    }

    for (i = R_NUM_AUTO_IMG, image = r_images + i; i < r_numImages; i++, image++) {
        if (!image->name[0])
            continue;        // free image_t slot
        if (image->registration_sequence == r_registration_sequence)
            continue;        // used this sequence
        if (image->flags & (IF_PERMANENT | IF_SCRAP))
            continue;        // don't free pics

        bool force_evict = (image->registration_sequence == (unsigned)-1) ||
                           (image->fs_generation != cur_fs_gen) ||
                           !image->upload_width || !image->upload_height ||
                           !cands;
        if (force_evict) {
            List_Remove(&image->entry);
            IMG_Unload(image);
            memset(image, 0, sizeof(*image));
            if (i < r_image_free_hint)
                r_image_free_hint = i;
            count++;
        } else {
            uint64_t est = image->gpu_bytes
                ? (uint64_t)image->gpu_bytes
                : (uint64_t)image->upload_width * (uint64_t)image->upload_height * 4ULL;
            cands[cand_count++] = (r_lru_candidate_t) {
                .item_index = (uint32_t)i,
                .last_registration_seq = image->registration_sequence,
                .estimated_bytes = est,
                .keep = false,
            };
        }
    }

    uint32_t retained = 0, evicted = 0;
    if (cands && cand_count > 0) {
        R_TexLru_SelectRetained(cands, cand_count, lru_budget, &retained, &evicted);
        for (uint32_t k = 0; k < cand_count; k++) {
            if (!cands[k].keep) {
                image = &r_images[cands[k].item_index];
                List_Remove(&image->entry);
                IMG_Unload(image);
                memset(image, 0, sizeof(*image));
                if ((int)cands[k].item_index < r_image_free_hint)
                    r_image_free_hint = (int)cands[k].item_index;
                count++;
            }
        }
    }
    free(cands);

    if (count || retained)
        Com_DPrintf("%s: %i images freed, %u retained in cross-map LRU\n",
                    __func__, count, retained);
    IMG_UpdateAssetResidency((uint32_t)count);
}

bool IMG_DecodeImageForStreaming(const image_t *img, byte **out_pic, int *out_w, int *out_h)
{
    if (!img || !img->name[0] || !out_pic || !out_w || !out_h)
        return false;
    *out_pic = NULL;
    *out_w = 0;
    *out_h = 0;

    void *raw = NULL;
    int len = FS_LoadFile(img->name, &raw);
    if (!raw || len <= 0) {
        if (raw)
            FS_FreeFile(raw);
        return false;
    }

    const char *ext = COM_FileExtension(img->name);
    if (ext && *ext == '.')
        ext++;
    int fmt = IM_MAX;
    if (ext && *ext) {
        for (int i = 0; i < IM_MAX; i++) {
            if (img_loaders[i].ext[0] && !Q_stricmp(ext, img_loaders[i].ext)) {
                fmt = i;
                break;
            }
        }
    }
    if (fmt >= IM_MAX || !img_loaders[fmt].load) {
        FS_FreeFile(raw);
        return false;
    }

    image_t tmp = *img;
    byte *pic = NULL;
    int ret = img_loaders[fmt].load((const byte *)raw, (size_t)len, &tmp, &pic);
    FS_FreeFile(raw);
    if (ret < 0 || !pic || tmp.upload_width <= 0 || tmp.upload_height <= 0) {
        if (pic)
            IMG_FreePixels(pic);
        return false;
    }

    *out_pic = pic;
    *out_w = tmp.upload_width;
    *out_h = tmp.upload_height;
    return true;
}

static uint32_t gl_tex_evictions_total = 0;

void IMG_UpdateAssetResidency(uint32_t evictions)
{
    gl_tex_evictions_total += evictions;
    uint64_t vram = 0;
    uint32_t cnt = 0;
    for (int i = R_NUM_AUTO_IMG; i < r_numImages; i++) {
        const image_t *img = &r_images[i];
        if (!img->name[0] || !img->texnum || (img->flags & IF_SCRAP))
            continue;
        cnt++;
        vram += img->gpu_bytes
            ? (uint64_t)img->gpu_bytes
            : (uint64_t)max(img->upload_width, 1) * (uint64_t)max(img->upload_height, 1) * 4ULL;
        vram += (uint64_t)img->pbr_vram_bytes;
    }
    r_mip_stream_stats_t ms;
    R_MipStream_GetStats(&ms);
    r_fx_telemetry_t efx_t;
    R_EnhancedFX_GetTelemetry(&efx_t);
    vram += efx_t.atlas_vram_bytes;
    R_AssetResidency_SetCategory(R_ASSET_CAT_TEXTURES, efx_t.atlas_ram_bytes, vram, cnt,
                                 gl_tex_evictions_total + ms.demotion_count,
                                 R_MipStream_GetBudgetBytes());
}

void IMG_FreeAll(void)
{
    image_t *image;
    int i, count = 0;

    IMG_DrainMipStreaming();

    for (i = R_NUM_AUTO_IMG, image = r_images + i; i < r_numImages; i++, image++) {
        if (!image->name[0])
            continue;        // free image_t slot
        // free it
        IMG_Unload(image);

        memset(image, 0, sizeof(*image));
        count++;
    }

    if (count)
        Com_DPrintf("%s: %i images freed\n", __func__, count);

    for (i = 0; i < RIMAGES_HASH; i++)
        List_Init(&r_imageHash[i]);

    // &r_images[0] == R_NOTEXTURE
    r_numImages = R_NUM_AUTO_IMG;
    r_image_free_hint = R_NUM_AUTO_IMG;
    gl_tex_evictions_total = 0;
    R_MipStream_Reset();
    IMG_UpdateAssetResidency(0);
}

/*
===============
R_GetPalette

===============
*/
void IMG_GetPalette(void)
{
    byte        pal[PCX_PALETTE_SIZE], *src, *data;
    int         i, ret;

    if (Com_GameIsUfoAI()) {
        for (i = 0; i < 255; i++)
            d_8to24table[i] = COLOR_RGB((byte)i, (byte)i, (byte)i).u32;
        d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        if (!Q1_Palette_Load()) {
            Com_WPrintf("Couldn't load gfx/palette.lmp; using fallback grayscale palette for q1.\n");
        }
        const uint32_t *q1_pal = Q1_Palette_RGBA_Alpha();
        memcpy(d_8to24table, q1_pal, sizeof(d_8to24table));
        return;
    }

    if (Com_GameIsDaikatana()) {
        ret = FS_LoadFile("pics/colormap.bmp", (void **)&data);
        if (data && ret > 0) {
            bool ok = DK_ExtractBmpPalette(data, (size_t)ret, pal);
            FS_FreeFile(data);
            if (ok) {
                for (i = 0, src = pal; i < 255; i++, src += 3)
                    d_8to24table[i] = COLOR_RGB(src[0], src[1], src[2]).u32;
                d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
                return;
            }
        }
        Com_WPrintf("Couldn't load pics/colormap.bmp; using fallback grayscale palette for daikatana.\n");
        for (i = 0; i < 255; i++)
            d_8to24table[i] = COLOR_RGB((byte)i, (byte)i, (byte)i).u32;
        d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
        return;
    }

    if (Com_GameIsAnachronox()) {
        ret = FS_LoadFile("graphics/fonts/conchars.pcx", (void **)&data);
        if (data) {
            int pcx_ret = load_pcx(data, ret, NULL, pal, NULL);
            FS_FreeFile(data);
            if (pcx_ret >= 0) {
                for (i = 0, src = pal; i < 255; i++, src += 3)
                    d_8to24table[i] = COLOR_RGB(src[0], src[1], src[2]).u32;
                d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
                return;
            }
        }
        for (i = 0; i < 255; i++)
            d_8to24table[i] = COLOR_RGB((byte)i, (byte)i, (byte)i).u32;
        d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
        return;
    }

    // get the palette
    ret = FS_LoadFile(R_COLORMAP_PCX, (void **)&data);
    if (!data)
        goto fail;

    ret = load_pcx(data, ret, NULL, pal, NULL);

    FS_FreeFile(data);

    if (ret < 0)
        goto fail;

    for (i = 0, src = pal; i < 255; i++, src += 3)
        d_8to24table[i] = COLOR_RGB(src[0], src[1], src[2]).u32;

    // 255 is transparent
    d_8to24table[i] = COLOR_RGBA(src[0], src[1], src[2], 0).u32;
    return;

fail:
    {
        const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
        const char *base_game = FS_BaseGame();
        if (Com_GameIsKMQ2() || Com_GameIsAQtion() || Com_GameIsDDay() ||
            Com_GameIsPaintball2() || Com_GameIsSiN() || Com_GameIsHeretic2() || Com_GameIsSoF()) {
            Com_WPrintf("Couldn't load %s (%s); using built-in fallback palette for profile '%s'.\n",
                        R_COLORMAP_PCX, Q_ErrorString(ret), profile ? profile->key : base_game);
            for (i = 0; i < 255; i++)
                d_8to24table[i] = COLOR_RGB((byte)i, (byte)i, (byte)i).u32;
            d_8to24table[255] = COLOR_RGBA(0, 0, 0, 0).u32;
            return;
        }
        Com_Error(ERR_FATAL,
                  "Couldn't load %s: %s\n"
                  "Active profile: %s | basedir: '%s' | homedir: '%s'\n"
                  "Verify that +set basedir points to the parent directory containing '%s/' (not '%s/' itself).",
                  R_COLORMAP_PCX, Q_ErrorString(ret),
                  profile ? profile->key : "unknown",
                  sys_basedir ? sys_basedir->string : "",
                  sys_homedir ? sys_homedir->string : "",
                  base_game, base_game);
    }
}

static const cmdreg_t img_cmd[] = {
    { "imagelist", IMG_List_f, IMG_List_c },
    { "screenshot", IMG_ScreenShot_f },
#if USE_TGA
    { "screenshottga", IMG_ScreenShotTGA_f },
#endif
#if USE_JPG
    { "screenshotjpg", IMG_ScreenShotJPG_f },
#endif
#if USE_PNG
    { "screenshotpng", IMG_ScreenShotPNG_f },
#endif
    { "screenshotpfm", IMG_ScreenShotPFM_f },

    { NULL }
};

void IMG_Init(void)
{
    int i;

    Q_assert(!r_numImages);

#if USE_PNG || USE_JPG || USE_TGA || USE_DDS
    r_override_textures = Cvar_Get("r_override_textures", "1", CVAR_FILES);
    r_texture_formats = Cvar_Get("r_texture_formats", R_TEXTURE_FORMATS, 0);
    r_texture_formats->changed = r_texture_formats_changed;
    r_texture_formats_changed(r_texture_formats);
    r_texture_overrides = Cvar_Get("r_texture_overrides", "-1", CVAR_FILES);
#endif

#if USE_PNG || USE_JPG || USE_TGA
#if USE_PNG
    r_screenshot_format = Cvar_Get("r_screenshot_format", "png", 0);
    r_screenshot_format_legacy = Cvar_Get("gl_screenshot_format", r_screenshot_format->string,
                                          CVAR_NOARCHIVE);
#elif USE_JPG
    r_screenshot_format = Cvar_Get("r_screenshot_format", "jpg", 0);
    r_screenshot_format_legacy = Cvar_Get("gl_screenshot_format", r_screenshot_format->string,
                                          CVAR_NOARCHIVE);
#endif
#if USE_JPG || USE_PNG
    r_screenshot_async = Cvar_Get("r_screenshot_async", "1", 0);
    r_screenshot_async_legacy = Cvar_Get("gl_screenshot_async", r_screenshot_async->string,
                                         CVAR_NOARCHIVE);
#endif
#if USE_JPG
    r_screenshot_quality = Cvar_Get("r_screenshot_quality", "90", 0);
    r_screenshot_quality_legacy = Cvar_Get("gl_screenshot_quality", r_screenshot_quality->string,
                                           CVAR_NOARCHIVE);
#endif
#if USE_PNG
    r_screenshot_compression = Cvar_Get("r_screenshot_compression", "6", 0);
    r_screenshot_compression_legacy = Cvar_Get("gl_screenshot_compression",
                                               r_screenshot_compression->string, CVAR_NOARCHIVE);
#endif
    r_screenshot_dir = Cvar_Get("r_screenshot_dir", "", CVAR_NOARCHIVE);
    r_screenshot_template = Cvar_Get("r_screenshot_template", "quakeXXX", 0);
    r_screenshot_template_legacy = Cvar_Get("gl_screenshot_template", r_screenshot_template->string,
                                            CVAR_NOARCHIVE);
    r_screenshot_timestamp = Cvar_Get("r_screenshot_timestamp", "1", CVAR_ARCHIVE);
    r_screenshot_alias_register();
#endif // USE_PNG || USE_JPG || USE_TGA

    r_glowmaps = Cvar_Get("r_glowmaps", "1", CVAR_FILES);
    r_texture_lru_mb = Cvar_Get("r_texture_lru_mb", "-1", CVAR_ARCHIVE);

    Cmd_Register(img_cmd);

    for (i = 0; i < RIMAGES_HASH; i++)
        List_Init(&r_imageHash[i]);

    // &r_images[0] == R_NOTEXTURE
    r_numImages = R_NUM_AUTO_IMG;
    
    // &r_images[R_NUM_AUTO_IMG] == white pic
    GL_R_RegisterImage("_white", IT_PIC, IF_PERMANENT | IF_REPEAT | IF_SPECIAL);
}

void IMG_Shutdown(void)
{
#if USE_PNG || USE_JPG || USE_TGA || USE_DDS
    if (r_texture_formats && r_texture_formats->changed == r_texture_formats_changed)
        r_texture_formats->changed = NULL;
#endif
#if USE_PNG || USE_JPG || USE_TGA
    r_screenshot_alias_unregister();
#endif
    Cmd_Deregister(img_cmd);
    memset(gl_glow_miss_cache, 0, sizeof(gl_glow_miss_cache));
    gl_glow_miss_fs_gen = 0;
    memset(r_images, 0, R_NUM_AUTO_IMG * sizeof(r_images[0]));   // clear R_NOTEXTURE
    r_numImages = 0;
}
