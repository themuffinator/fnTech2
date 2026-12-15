/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2003-2006 Andrey Nazarov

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

#pragma once

//
// images.h -- common image manager
//

#include "shared/list.h"
#include "common/files.h"
#include "common/zone.h"
#include "common/error.h"
#include "refresh/refresh.h"
#include "renderer/ktx2.h"

#define IMG_AllocPixels(x)  FS_AllocTempMem(x)
#define IMG_FreePixels(x)   FS_FreeTempMem(x)

#define LUMINANCE(r, g, b) ((r) * 0.2126f + (g) * 0.7152f + (b) * 0.0722f)

// absolute limit for OpenGL renderer
#define MAX_TEXTURE_SIZE    8192

typedef enum {
    IM_PCX,
    IM_WAL,
    IM_SWL,
    IM_LMP,
    IM_M8,
    IM_M32,
    IM_BMP,
#if USE_TGA
    IM_TGA,
#endif
#if USE_JPG
    IM_JPG,
#endif
#if USE_PNG
    IM_PNG,
#endif
    IM_DDS,
    IM_KTX2,
    IM_ATD,
    IM_MAX
} imageformat_t;

typedef struct image_s {
    list_t          entry;
    char            name[MAX_QPATH]; // game path
    uint8_t         baselen; // without extension
    uint8_t         type;
    imageflags_t    flags;
    uint16_t        width, height; // source image
    uint16_t        upload_width, upload_height; // after power of two and picmip
    unsigned        registration_sequence;
    unsigned        texnum, texnum2; // gl texture binding
    unsigned        texnum_normal, texnum_orm; // REND-10 linear PBR companions
    uint32_t        pbr_flags;
    int             pbr_built_mode;
    uint32_t        pbr_vram_bytes;
    float           pbr_roughness;
    float           pbr_metallic;
    float           pbr_normal_scale;
    float           pbr_parallax_scale;
    float           pbr_ior;
    float           pbr_emissive_scale;
    float           pbr_sss_strength;
    vec3_t          pbr_sss_color;
    float           pbr_clearcoat_strength;
    float           pbr_clearcoat_roughness;
    float           pbr_wetness_scale;
    uint32_t        gpu_bytes; // estimated VRAM footprint (PERF-08/PERF-11)
    uint64_t        fs_generation; // FS_Restart generation for LRU validity (PERF-11)
    float           sl, sh, tl, th;
    float           aspect;
    uint64_t        last_modified;
    uint32_t        mip_touch_frame; // per-frame R_MipStream_Touch dedup (PERF-13)
    bool            bindless_locked; // ARB_bindless_texture handle created (PERF-09)
} image_t;

#define MAX_RIMAGES     8192

extern image_t  r_images[MAX_RIMAGES];
extern int      r_numImages;

extern unsigned r_registration_sequence;

#define R_NUM_AUTO_IMG  3
#define R_NOTEXTURE     (&r_images[0])
#define R_SHELLTEXTURE  (&r_images[1])
#define R_SKYTEXTURE    (&r_images[2])

extern uint32_t d_8to24table[256];

image_t *IMG_Find(const char *name, imagetype_t type, imageflags_t flags);
bool IMG_DecodeRgbaForPbr(const image_t *image, int *out_w, int *out_h, byte **out_rgba);
void IMG_PrefetchWalls(const char *const *paths, const imageflags_t *flags_arr,
                       uint32_t count);
void IMG_FreeUnused(void);
void IMG_FreeAll(void);
void IMG_Init(void);
void IMG_Shutdown(void);
void IMG_GetPalette(void);

image_t *IMG_ForHandle(qhandle_t h);

void IMG_Unload(image_t *image);
void IMG_Load(image_t *image, byte *pic);
bool IMG_LoadCompressed(image_t *image, const r_compressed_image_t *cimg);

typedef struct screenshot_s screenshot_t;

typedef int (*save_cb_t)(const screenshot_t *);

struct screenshot_s {
    save_cb_t save_cb;
    byte *pixels;
    FILE *fp;
    char *filename;
    int width, height, rowbytes, bpp, status, param;
    bool async;
};

int IMG_ReadPixels(screenshot_t *s);
bool IMG_ReadLinearFloatPixels(int *out_width, int *out_height, float **out_rgb_floats);

qhandle_t GL_R_RegisterImage(const char *name, imagetype_t type, imageflags_t flags);
qhandle_t GL_R_RegisterRawImage(const char *name, int width, int height, byte *pic,
                                imagetype_t type, imageflags_t flags);
void GL_R_AttachRawGlowmap(image_t *base, int width, int height, const byte *glow_rgba);
void GL_R_AttachGlowmapFile(image_t *base, const char *path);
void GL_R_UnregisterImage(qhandle_t handle);
bool GL_R_GetPicSize(int *w, int *h, qhandle_t pic);

/* PERF-13: progressive mip streaming & unified asset residency hooks */
bool IMG_DecodeImageForStreaming(const image_t *img, byte **out_pic, int *out_w, int *out_h);
void IMG_TickMipStreaming(uint64_t frame_num);
void IMG_DrainMipStreaming(void);
void IMG_UpdateAssetResidency(uint32_t evictions);
