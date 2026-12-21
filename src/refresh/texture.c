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

#include "gl.h"
#include "renderer/cvar_sync.h"
#include "common/game_profile.h"
#include "common/jobs.h"
#include "common/mem_budget.h"
#include "common/prompt.h"
#include "renderer/decals.h"
#include "renderer/asset_residency.h"
#include "renderer/dof_params.h"
#include "renderer/fx_atlas.h"
#include "renderer/image_codec.h"
#include "renderer/material.h"
#include "renderer/render_scale.h"

static int gl_filter_min;
static int gl_filter_max;
static float gl_filter_anisotropy;
static int gl_tex_alpha_format;
static int gl_tex_solid_format;
static int refraction_width;
static int refraction_height;
static GLenum gl_post_internal_format = GL_RGBA8;
static GLenum gl_post_format = GL_RGBA;
static GLenum gl_post_type = GL_UNSIGNED_BYTE;
static GLenum gl_post_depth_internal_format;
static GLenum gl_post_depth_format;
static GLenum gl_post_depth_type;
static bool gl_hdr_warned;
static bool gl_bloom_mrt_warned;
static bool gl_dof_warned;
static bool gl_msaa_warned;
static int gl_exposure_alloc_w;
static GLenum gl_exposure_alloc_format;
static GLenum gl_bloom_alloc_format;

static int upload_width;
static int upload_height;
static uint32_t upload_bytes;
static bool upload_alpha;
static GLenum upload_target;

static cvar_t *r_gpu_compressed_textures;
static cvar_t *r_gpu_mipmaps;

static cvar_t *gl_noscrap;
static cvar_t *gl_round_down;
static cvar_t *gl_picmip;
static cvar_t *r_picmip;
static cvar_t *r_nomip;
static cvar_t *r_picmip_filter;
static cvar_t *r_picmip_filter_legacy;
static cvar_t *gl_downsample_skins;
static cvar_t *gl_gamma_scale_pics;
static cvar_t *gl_bilerp_chars;
static cvar_t *gl_bilerp_pics;
static cvar_t *gl_bilerp_skies;
static cvar_t *gl_upscale_pcx;
static cvar_t *gl_texturemode;
static cvar_t *r_texture_filter;
static cvar_t *gl_texturebits;
static cvar_t *gl_anisotropy;
static cvar_t *r_anisotropy;
static cvar_t *gl_saturation;
static cvar_t *r_texture_saturation;
static cvar_t *gl_gamma;
static cvar_t *vid_gamma_legacy;
static cvar_t *gl_invert;
static cvar_t *gl_partshape;
static cvar_t *gl_cubemaps;
static cvar_t *r_intensity;

cvar_t *gl_intensity;

static int GL_UpscaleLevel(int width, int height, imagetype_t type, imageflags_t flags);
static void GL_Upload32(byte *data, int width, int height, int baselevel, imagetype_t type, imageflags_t flags, const image_t *image);
static void GL_Upscale32(byte *data, int width, int height, int maxlevel, imagetype_t type, imageflags_t flags, const image_t *image);
static void GL_SetFilterAndRepeat(imagetype_t type, imageflags_t flags);
static void GL_SetCubemapFilterAndRepeat(void);
static void GL_InitRawTexture(void);

typedef struct {
    const char *name;
    int minimize, maximize;
} glmode_t;

static const glmode_t filterModes[] = {
    { "GL_NEAREST", GL_NEAREST, GL_NEAREST },
    { "GL_LINEAR", GL_LINEAR, GL_LINEAR },
    { "GL_NEAREST_MIPMAP_NEAREST", GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST },
    { "GL_LINEAR_MIPMAP_NEAREST", GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR },
    { "GL_NEAREST_MIPMAP_LINEAR", GL_NEAREST_MIPMAP_LINEAR, GL_NEAREST },
    { "GL_LINEAR_MIPMAP_LINEAR", GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR },
    { "MAG_NEAREST", GL_LINEAR_MIPMAP_LINEAR, GL_NEAREST },
};

static const int numFilterModes = q_countof(filterModes);

static void update_image_params(unsigned mask)
{
    int             i;
    const image_t   *image;

    for (i = 0, image = r_images; i < r_numImages; i++, image++) {
        if (!image->name[0])
            continue;
        if (!(mask & BIT(image->type)))
            continue;
        if (!image->texnum)
            continue;

        if (image->flags & IF_CUBEMAP) {
            GL_ForceCubemap(image->texnum);
            GL_SetCubemapFilterAndRepeat();
        } else if (!image->bindless_locked) {
            GL_ForceTexture(TMU_TEXTURE, image->texnum);
            GL_SetFilterAndRepeat(image->type, image->flags);

            if (image->texnum2) {
                GL_ForceTexture(TMU_TEXTURE, image->texnum2);
                GL_SetFilterAndRepeat(image->type, image->flags);
            }
        }
    }
}

static bool gl_is_player_skin(const image_t *image)
{
    if (!image || image->type != IT_SKIN)
        return false;

    return !Q_stricmpn(image->name, "players/", sizeof("players/") - 1);
}

static bool gl_should_picmip(imagetype_t type, const image_t *image)
{
    int filter = r_picmip_filter ? r_picmip_filter->integer : 0;

    if (r_nomip && r_nomip->integer && type != IT_WALL)
        return false;

    switch (type) {
    case IT_WALL:
        return (filter & 4) == 0;
    case IT_SKY:
        return (filter & 8) == 0;
    case IT_SKIN: {
        if (!gl_downsample_skins || !gl_downsample_skins->integer)
            return false;

        bool is_player = gl_is_player_skin(image);
        if ((filter & 1) && !is_player)
            return false;
        if ((filter & 2) && is_player)
            return false;

        return true;
    }
    default:
        return false;
    }
}

static void gl_texturemode_changed(cvar_t *self)
{
    int i;

    if (!self)
        return;

    const cvar_t *filter = r_texture_filter ? r_texture_filter : self;

    for (i = 0; i < numFilterModes; i++)
        if (!Q_stricmp(filterModes[i].name, filter->string))
            break;

    if (i == numFilterModes) {
        Com_WPrintf("Bad texture mode: %s\n", filter->string);
        Cvar_Reset(r_texture_filter ? r_texture_filter : self);
        gl_filter_min = GL_LINEAR_MIPMAP_LINEAR;
        gl_filter_max = GL_LINEAR;
    } else {
        gl_filter_min = filterModes[i].minimize;
        gl_filter_max = filterModes[i].maximize;
    }

    // change all the existing mipmap texture objects
    update_image_params(BIT(IT_WALL) | BIT(IT_SKIN));
}

static void gl_texturemode_g(genctx_t *ctx)
{
    int i;

    ctx->ignorecase = true;
    for (i = 0; i < numFilterModes; i++)
        Prompt_AddMatch(ctx, filterModes[i].name);
}

static void gl_anisotropy_changed(cvar_t *self)
{
    if (!self || !qglGetFloatv || (!gl_config.ver_gl && !gl_config.ver_es))
        return;

    GLfloat value = 1;

    if (!(gl_config.caps & QGL_CAP_TEXTURE_ANISOTROPY))
        return;

    qglGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &value);
    gl_filter_anisotropy = Cvar_ClampValue(
        r_anisotropy ? r_anisotropy : self, 1, value);

    // change all the existing mipmap texture objects
    update_image_params(BIT(IT_WALL) | BIT(IT_SKIN));
}

static void gl_bilerp_chars_changed(cvar_t *self)
{
    // change all the existing charset texture objects
    update_image_params(BIT(IT_FONT));
}

static void gl_bilerp_pics_changed(cvar_t *self)
{
    // change all the existing pic texture objects
    update_image_params(BIT(IT_PIC));
    if (r_numImages)
        GL_InitRawTexture();
}

static void gl_bilerp_skies_changed(cvar_t *self)
{
    // change all the existing sky texture objects
    update_image_params(BIT(IT_SKY));
}

static void gl_texturebits_changed(cvar_t *self)
{
    if (!(gl_config.caps & QGL_CAP_TEXTURE_BITS)) {
        gl_tex_alpha_format = GL_RGBA;
        gl_tex_solid_format = GL_RGBA;
    } else if (self->integer > 16) {
        gl_tex_alpha_format = GL_RGBA8;
        gl_tex_solid_format = GL_RGB8;
    } else if (self->integer > 8)  {
        gl_tex_alpha_format = GL_RGBA4;
        gl_tex_solid_format = GL_RGB5;
    } else if (self->integer > 0)  {
        gl_tex_alpha_format = GL_RGBA2;
        gl_tex_solid_format = GL_R3_G3_B2;
    } else {
        gl_tex_alpha_format = GL_RGBA;
        gl_tex_solid_format = GL_RGB;
    }
}

/*
=========================================================

IMAGE PROCESSING

=========================================================
*/

static void IMG_ResampleTexture(const byte *in, int inwidth, int inheight,
                                byte *out, int outwidth, int outheight)
{
    int         i, j;
    const byte  *inrow1, *inrow2;
    unsigned    frac, fracstep;
    static unsigned p1[MAX_TEXTURE_SIZE], p2[MAX_TEXTURE_SIZE];
    const byte  *pix1, *pix2, *pix3, *pix4;
    float       heightScale;

    Q_assert(outwidth <= MAX_TEXTURE_SIZE);
    fracstep = inwidth * 0x10000 / outwidth;

    frac = fracstep >> 2;
    for (i = 0; i < outwidth; i++) {
        p1[i] = 4 * (frac >> 16);
        frac += fracstep;
    }
    frac = 3 * (fracstep >> 2);
    for (i = 0; i < outwidth; i++) {
        p2[i] = 4 * (frac >> 16);
        frac += fracstep;
    }

    heightScale = (float)inheight / outheight;
    inwidth <<= 2;
    for (i = 0; i < outheight; i++) {
        inrow1 = in + inwidth * (int)((i + 0.25f) * heightScale);
        inrow2 = in + inwidth * (int)((i + 0.75f) * heightScale);
        for (j = 0; j < outwidth; j++) {
            pix1 = inrow1 + p1[j];
            pix2 = inrow1 + p2[j];
            pix3 = inrow2 + p1[j];
            pix4 = inrow2 + p2[j];
            out[0] = (pix1[0] + pix2[0] + pix3[0] + pix4[0]) >> 2;
            out[1] = (pix1[1] + pix2[1] + pix3[1] + pix4[1]) >> 2;
            out[2] = (pix1[2] + pix2[2] + pix3[2] + pix4[2]) >> 2;
            out[3] = (pix1[3] + pix2[3] + pix3[3] + pix4[3]) >> 2;
            out += 4;
        }
    }
}

static void IMG_MipMap(byte *out, const byte *in, int width, int height)
{
    if (width <= 0 || height <= 0)
        return;

    const int out_w = max(width >> 1, 1);
    const int out_h = max(height >> 1, 1);
    const size_t stride = (size_t)width * 4u;

    for (int y = 0; y < out_h; y++) {
        const int y0 = min(y * 2, height - 1);
        const int y1 = min(y0 + 1, height - 1);
        const byte *row0 = in + (size_t)y0 * stride;
        const byte *row1 = in + (size_t)y1 * stride;
        for (int x = 0; x < out_w; x++, out += 4) {
            const int x0 = min(x * 2, width - 1);
            const int x1 = min(x0 + 1, width - 1);
            const byte *p00 = row0 + (size_t)x0 * 4u;
            const byte *p10 = row0 + (size_t)x1 * 4u;
            const byte *p01 = row1 + (size_t)x0 * 4u;
            const byte *p11 = row1 + (size_t)x1 * 4u;
            out[0] = (byte)((p00[0] + p10[0] + p01[0] + p11[0]) >> 2);
            out[1] = (byte)((p00[1] + p10[1] + p01[1] + p11[1]) >> 2);
            out[2] = (byte)((p00[2] + p10[2] + p01[2] + p11[2]) >> 2);
            out[3] = (byte)((p00[3] + p10[3] + p01[3] + p11[3]) >> 2);
        }
    }
}

static bool gl_srgb_lut_ready = false;
static float gl_srgb_to_lin_lut[256];
static byte gl_lin_to_srgb_lut[4097];

static void GL_EnsureSrgbLut(void)
{
    if (gl_srgb_lut_ready)
        return;
    for (int i = 0; i < 256; i++)
        gl_srgb_to_lin_lut[i] = R_Hdr_SrgbToLinear((float)i * (1.0f / 255.0f));
    for (int i = 0; i <= 4096; i++) {
        int enc = (int)(R_Hdr_LinearToSrgb((float)i * (1.0f / 4096.0f)) * 255.0f + 0.5f);
        gl_lin_to_srgb_lut[i] = (byte)Q_clip(enc, 0, 255);
    }
    gl_srgb_lut_ready = true;
}

static void IMG_MipMapSrgb(byte *out, const byte *in, int width, int height)
{
    if (width <= 0 || height <= 0)
        return;

    GL_EnsureSrgbLut();
    const int out_w = max(width >> 1, 1);
    const int out_h = max(height >> 1, 1);
    const size_t stride = (size_t)width * 4u;

    for (int y = 0; y < out_h; y++) {
        const int y0 = min(y * 2, height - 1);
        const int y1 = min(y0 + 1, height - 1);
        const byte *row0 = in + (size_t)y0 * stride;
        const byte *row1 = in + (size_t)y1 * stride;
        for (int x = 0; x < out_w; x++, out += 4) {
            const int x0 = min(x * 2, width - 1);
            const int x1 = min(x0 + 1, width - 1);
            const byte *p00 = row0 + (size_t)x0 * 4u;
            const byte *p10 = row0 + (size_t)x1 * 4u;
            const byte *p01 = row1 + (size_t)x0 * 4u;
            const byte *p11 = row1 + (size_t)x1 * 4u;
            for (int c = 0; c < 3; c++) {
                float avg = 0.25f * (gl_srgb_to_lin_lut[p00[c]] +
                                     gl_srgb_to_lin_lut[p10[c]] +
                                     gl_srgb_to_lin_lut[p01[c]] +
                                     gl_srgb_to_lin_lut[p11[c]]);
                if (avg <= 0.0031308f) {
                    int enc = (int)(avg * (12.92f * 255.0f) + 0.5f);
                    out[c] = (byte)Q_clip(enc, 0, 255);
                } else {
                    int idx = (int)(avg * 4096.0f + 0.5f);
                    out[c] = gl_lin_to_srgb_lut[Q_clip(idx, 0, 4096)];
                }
            }
            out[3] = (byte)((p00[3] + p10[3] + p01[3] + p11[3]) >> 2);
        }
    }
}

static bool GL_UseSrgbFormat(imagetype_t type, imageflags_t flags)
{
    if (!GL_IsLinearPipeline())
        return false;
    if (gl_config.ver_gl < QGL_VER(2, 1) && gl_config.ver_es < QGL_VER(3, 0))
        return false;
    if (flags & (IF_NO_COLOR_ADJUST | IF_LINEAR | IF_SCRAP))
        return false;
    if (flags & IF_SRGB)
        return true;
    return (type == IT_WALL || type == IT_SKIN || type == IT_SPRITE || type == IT_SKY);
}

/*
=============================================================================

  SCRAP ALLOCATION

  Allocate all the little status bar objects into a single texture
  to crutch up inefficient hardware / drivers

=============================================================================
*/

#define SCRAP_BLOCK_WIDTH       256
#define SCRAP_BLOCK_HEIGHT      256

static uint16_t scrap_inuse[SCRAP_BLOCK_WIDTH];
static byte scrap_data[SCRAP_BLOCK_WIDTH * SCRAP_BLOCK_HEIGHT * 4];
static bool scrap_dirty;

#define Scrap_AllocBlock(w, h, s, t) \
    GL_AllocBlock(SCRAP_BLOCK_WIDTH, SCRAP_BLOCK_HEIGHT, scrap_inuse, w, h, s, t)

static void Scrap_Init(void)
{
    // make scrap texture initially transparent
    memset(scrap_inuse, 0, sizeof(scrap_inuse));
    memset(scrap_data, 0, sizeof(scrap_data));
    scrap_dirty = false;
}

void Scrap_Upload(void)
{
    byte *data;
    int maxlevel;

    if (!scrap_dirty)
        return;

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_SCRAP);

    // make a copy so that effects like gamma scaling don't accumulate
    data = FS_AllocTempMem(sizeof(scrap_data));
    memcpy(data, scrap_data, sizeof(scrap_data));

    maxlevel = GL_UpscaleLevel(SCRAP_BLOCK_WIDTH, SCRAP_BLOCK_HEIGHT, IT_PIC, IF_SCRAP);
    if (maxlevel) {
        GL_Upscale32(data, SCRAP_BLOCK_WIDTH, SCRAP_BLOCK_HEIGHT, maxlevel, IT_PIC, IF_SCRAP, NULL);
        GL_SetFilterAndRepeat(IT_PIC, IF_SCRAP | IF_UPSCALED);
    } else {
        GL_Upload32(data, SCRAP_BLOCK_WIDTH, SCRAP_BLOCK_HEIGHT, maxlevel, IT_PIC, IF_SCRAP, NULL);
        GL_SetFilterAndRepeat(IT_PIC, IF_SCRAP);
    }

    FS_FreeTempMem(data);

    scrap_dirty = false;
}

//=======================================================

static byte gammatable[256];
static byte intensitytable[256];
static byte gammaintensitytable[256];
static float colorscale;
static bool lightscale;

static void gl_texture_saturation_changed(cvar_t *self)
{
    if (!self)
        return;

    // This setting is applied while material pixels are registered. CVAR_FILES
    // requests the normal image reload; keeping the cached scale in sync also
    // makes the renderer's current registration state unambiguous.
    colorscale = Cvar_ClampValue(
        r_texture_saturation ? r_texture_saturation : self, 0, 1);
}

/*
================
GL_GrayScaleTexture

Transform to grayscale by replacing color components with
overall pixel luminance computed from weighted color sum
================
*/
static int GL_GrayScaleTexture(byte *in, int inwidth, int inheight, imagetype_t type, imageflags_t flags)
{
    int     i, c;
    byte    *p;
    float   r, g, b, y;

    if (type != IT_WALL)
        return gl_tex_solid_format; // only grayscale world textures
    if (flags & IF_TURBULENT)
        return gl_tex_solid_format; // don't grayscale turbulent surfaces
    if (flags & IF_NO_COLOR_ADJUST)
        return gl_tex_solid_format;
    if (colorscale == 1)
        return gl_tex_solid_format;

    p = in;
    c = inwidth * inheight;

    for (i = 0; i < c; i++, p += 4) {
        r = p[0];
        g = p[1];
        b = p[2];
        y = LUMINANCE(r, g, b);
        p[0] = y + (r - y) * colorscale;
        p[1] = y + (g - y) * colorscale;
        p[2] = y + (b - y) * colorscale;
    }

    if (colorscale == 0 && (gl_config.caps & QGL_CAP_TEXTURE_BITS))
        return GL_LUMINANCE;

    return gl_tex_solid_format;
}

/*
================
GL_LightScaleTexture

Scale up the pixel values in a texture to increase the
lighting range
================
*/
static void GL_LightScaleTexture(byte *in, int inwidth, int inheight, imagetype_t type, imageflags_t flags)
{
    int     i, c;
    byte    *p;

    if (r_config.flags & QVF_GAMMARAMP)
        return;
    if (flags & IF_NO_COLOR_ADJUST)
        return;
    if (!lightscale)
        return;

    p = in;
    c = inwidth * inheight;

    if (type == IT_WALL || type == IT_SKIN) {
        for (i = 0; i < c; i++, p += 4) {
            p[0] = gammaintensitytable[p[0]];
            p[1] = gammaintensitytable[p[1]];
            p[2] = gammaintensitytable[p[2]];
        }
    } else if (gl_gamma_scale_pics->integer) {
        for (i = 0; i < c; i++, p += 4) {
            p[0] = gammatable[p[0]];
            p[1] = gammatable[p[1]];
            p[2] = gammatable[p[2]];
        }
    }
}

static void GL_ColorInvertTexture(byte *in, int inwidth, int inheight, imagetype_t type, imageflags_t flags)
{
    int     i, c;
    byte    *p;

    if (type != IT_WALL)
        return; // only invert world textures
    if (flags & IF_TURBULENT)
        return; // don't invert turbulent surfaces
    if (flags & IF_NO_COLOR_ADJUST)
        return;
    if (!gl_invert->integer)
        return;

    p = in;
    c = inwidth * inheight;

    for (i = 0; i < c; i++, p += 4) {
        p[0] = 255 - p[0];
        p[1] = 255 - p[1];
        p[2] = 255 - p[2];
    }
}

static bool GL_TextureHasAlpha(const byte *data, int width, int height)
{
    int     i, c;

    c = width * height;
    for (i = 0, data += 3; i < c; i++, data += 4)
        if (*data != 255)
            return true;

    return false;
}

static bool GL_MakePowerOfTwo(int *width, int *height)
{
    if (!(*width & (*width - 1)) && !(*height & (*height - 1)))
        return true;    // already power of two

    if (gl_config.caps & QGL_CAP_TEXTURE_NON_POWER_OF_TWO)
        return false;   // assume full NPOT texture support

    *width = Q_npot32(*width);
    *height = Q_npot32(*height);
    return false;
}

static void GL_ClampTextureSize(int *width, int *height)
{
    while (*width > gl_config.max_texture_size ||
           *height > gl_config.max_texture_size) {
        *width >>= 1;
        *height >>= 1;
    }

    if (*width < 1)
        *width = 1;
    if (*height < 1)
        *height = 1;
}

/*
===============
GL_Upload32
===============
*/
static void GL_Upload32(byte *data, int width, int height, int baselevel, imagetype_t type, imageflags_t flags, const image_t *image)
{
    byte        *scaled;
    int         scaled_width, scaled_height, comp;
    bool        power_of_two;

    scaled_width = width;
    scaled_height = height;
    power_of_two = GL_MakePowerOfTwo(&scaled_width, &scaled_height);

    int auto_bias = 0;
    if (gl_should_picmip(type, image)) {
        // round world textures down, if requested
        if (type == IT_WALL && gl_round_down->integer) {
            if (scaled_width > width)
                scaled_width >>= 1;
            if (scaled_height > height)
                scaled_height >>= 1;
        }

        // let people sample down the world textures for speed, plus automatic
        // memory-pressure mip-bias & max-dimension ceiling on 32-bit / low-VRAM hosts
        cvar_t *picmip = r_picmip ? r_picmip : gl_picmip;
        int max_budget_dim = gl_config.max_texture_size;
        Com_MemBudget_GetLiveState(&auto_bias, &max_budget_dim);
        int shift = min(Cvar_ClampInteger(picmip, 0, 31) + max(auto_bias, 0), 31);
        scaled_width >>= shift;
        scaled_height >>= shift;
        if (max_budget_dim > 0) {
            while (scaled_width > max_budget_dim || scaled_height > max_budget_dim) {
                scaled_width >>= 1;
                scaled_height >>= 1;
            }
        }
    }

    // don't ever bother with >256 textures
    GL_ClampTextureSize(&scaled_width, &scaled_height);

    // Legacy env/ faces share one cubemap. GL_R_SetSky loads rt (+X) first.
    // TFoL mountains1 ships 512px walls but 256px caps. An incomplete cube
    // samples black, so match each following face to the first upload.
    const imageflags_t side_flags = IF_CUBEMAP | IF_TURBULENT;
    if (type == IT_SKY && (flags & side_flags) == side_flags && image != R_SKYTEXTURE) {
        static int side;
        if (upload_target == GL_TEXTURE_CUBE_MAP_POSITIVE_X)
            side = scaled_width;
        else if (side > 0 && (scaled_width != side || scaled_height != side)) {
            scaled_width = scaled_height = side;
            power_of_two = false; // the mip-only fast path cannot enlarge a face
        }
    }
    upload_width = scaled_width;
    upload_height = scaled_height;

    // set colorscale and lightscale before mipmap
    comp = GL_GrayScaleTexture(data, width, height, type, flags);
    GL_LightScaleTexture(data, width, height, type, flags);
    GL_ColorInvertTexture(data, width, height, type, flags);

    const bool use_srgb = GL_UseSrgbFormat(type, flags);

    if (scaled_width == width && scaled_height == height) {
        // optimized case, do nothing
        scaled = data;
    } else if (power_of_two) {
        // optimized case, use faster mipmap operation
        scaled = data;
        while (width > scaled_width || height > scaled_height) {
            if (use_srgb)
                IMG_MipMapSrgb(scaled, scaled, width, height);
            else
                IMG_MipMap(scaled, scaled, width, height);
            width >>= 1;
            height >>= 1;
            if (width < 1)
                width = 1;
            if (height < 1)
                height = 1;
        }
    } else {
        scaled = FS_AllocTempMem(scaled_width * scaled_height * 4);
        IMG_ResampleTexture(data, width, height, scaled,
                            scaled_width, scaled_height);
    }

    if (flags & IF_TRANSPARENT) {
        upload_alpha = true;
    } else if (flags & IF_OPAQUE) {
        upload_alpha = false;
    } else {
        // scan the texture for any non-255 alpha
        upload_alpha = GL_TextureHasAlpha(scaled, scaled_width, scaled_height);
    }

    if (upload_alpha)
        comp = gl_tex_alpha_format;
    if (use_srgb)
        comp = GL_SRGB8_ALPHA8;

    if (flags & IF_CUBEMAP) {
        qglTexImage2D(upload_target, baselevel, use_srgb ? GL_SRGB8_ALPHA8 : GL_RGBA, scaled_width,
                      scaled_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, scaled);
    } else {
        const bool check_oom =
            ((sizeof(void *) == 4) &&
             ((uint64_t)scaled_width * (uint64_t)scaled_height >= 512ULL * 512ULL)) ||
            (auto_bias > 0) ||
            (gl_showerrors && gl_showerrors->integer > 1) ||
            (Com_MemBudget_GetLiveState(NULL, NULL) != MEM_PRESSURE_NORMAL);
        if (check_oom) {
            // Clear any stale error, then retry at half resolution on GL_OUT_OF_MEMORY.
            while (qglGetError() != GL_NO_ERROR)
                ;
        }
        qglTexImage2D(GL_TEXTURE_2D, baselevel, comp, scaled_width,
                      scaled_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, scaled);
        if (check_oom) {
            while (qglGetError() == GL_OUT_OF_MEMORY && (scaled_width > 64 || scaled_height > 64)) {
                Com_MemBudget_NoteOOMFallback("opengl-texture-downscale");
                if (use_srgb)
                    IMG_MipMapSrgb(scaled, scaled, scaled_width, scaled_height);
                else
                    IMG_MipMap(scaled, scaled, scaled_width, scaled_height);
                scaled_width = max(scaled_width >> 1, 1);
                scaled_height = max(scaled_height >> 1, 1);
                upload_width = scaled_width;
                upload_height = scaled_height;
                qglTexImage2D(GL_TEXTURE_2D, baselevel, comp, scaled_width,
                              scaled_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, scaled);
            }
        }
    }

    c.texUploads++;
    uint64_t level0_bytes = (uint64_t)scaled_width * (uint64_t)scaled_height * 4ULL;
    c.textureUploadBytes += level0_bytes;
    upload_bytes = (uint32_t)min(level0_bytes, (uint64_t)UINT32_MAX);

    if (type == IT_WALL || type == IT_SKIN) {
        if (!use_srgb && qglGenerateMipmap && (!r_gpu_mipmaps || r_gpu_mipmaps->integer)) {
            qglGenerateMipmap(GL_TEXTURE_2D);
            upload_bytes = (uint32_t)min((level0_bytes * 4ULL) / 3ULL, (uint64_t)UINT32_MAX);
        } else {
            int miplevel = 0;

            while (scaled_width > 1 || scaled_height > 1) {
                if (use_srgb)
                    IMG_MipMapSrgb(scaled, scaled, scaled_width, scaled_height);
                else
                    IMG_MipMap(scaled, scaled, scaled_width, scaled_height);
                scaled_width >>= 1;
                scaled_height >>= 1;
                if (scaled_width < 1)
                    scaled_width = 1;
                if (scaled_height < 1)
                    scaled_height = 1;
                miplevel++;
                qglTexImage2D(GL_TEXTURE_2D, miplevel, comp, scaled_width,
                              scaled_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, scaled);
                uint64_t mip_b = (uint64_t)scaled_width * (uint64_t)scaled_height * 4ULL;
                c.textureUploadBytes += mip_b;
                upload_bytes = (uint32_t)min((uint64_t)upload_bytes + mip_b, (uint64_t)UINT32_MAX);
            }
        }
    }

    if (scaled != data)
        FS_FreeTempMem(scaled);
}

static int GL_UpscaleLevel(int width, int height, imagetype_t type, imageflags_t flags)
{
    int maxlevel;

    // only upscale pics, fonts and sprites
    if (type != IT_PIC && type != IT_FONT && type != IT_SPRITE)
        return 0;

    // only upscale 8-bit and small 32-bit pics
    if (!(flags & (IF_PALETTED | IF_SCRAP)))
        return 0;

    GL_MakePowerOfTwo(&width, &height);

    maxlevel = Cvar_ClampInteger(gl_upscale_pcx, 0, 2);
    while (maxlevel) {
        int maxsize = gl_config.max_texture_size >> maxlevel;

        // don't bother upscaling larger than max texture size
        if (width <= maxsize && height <= maxsize)
            break;

        maxlevel--;
    }

    return maxlevel;
}

static void GL_Upscale32(byte *data, int width, int height, int maxlevel, imagetype_t type, imageflags_t flags, const image_t *image)
{
    byte    *buffer;

    buffer = FS_AllocTempMem((width * height) << ((maxlevel + 1) * 2));

    if (maxlevel >= 2) {
        HQ4x_Render((uint32_t *)buffer, (uint32_t *)data, width, height);
        GL_Upload32(buffer, width * 4, height * 4, maxlevel - 2, type, flags, image);
    }

    if (maxlevel >= 1) {
        HQ2x_Render((uint32_t *)buffer, (uint32_t *)data, width, height);
        GL_Upload32(buffer, width * 2, height * 2, maxlevel - 1, type, flags, image);
    }

    FS_FreeTempMem(buffer);

    GL_Upload32(data, width, height, maxlevel, type, flags, image);

    if (gl_config.caps & QGL_CAP_TEXTURE_MAX_LEVEL)
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, maxlevel);

    // adjust LOD for resampled textures
    if (upload_width != width || upload_height != height) {
        float du    = upload_width / (float)width;
        float dv    = upload_height / (float)height;
        float bias  = -log2f(max(du, dv));

        if (gl_config.caps & QGL_CAP_TEXTURE_LOD_BIAS)
            qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, bias);
    }
}

static void GL_SetFilterAndRepeat(imagetype_t type, imageflags_t flags)
{
    if (type == IT_WALL || type == IT_SKIN) {
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_min);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);
    } else {
        bool    nearest;

        if (flags & IF_LINEAR) {
            nearest = false;
        } else if (flags & IF_NEAREST) {
            nearest = true;
        } else if (type == IT_FONT) {
            nearest = (gl_bilerp_chars->integer == 0);
        } else if (type == IT_PIC) {
            if (flags & IF_SCRAP)
                nearest = (gl_bilerp_pics->integer == 0 || gl_bilerp_pics->integer == 1);
            else
                nearest = (gl_bilerp_pics->integer == 0);
        } else if (type == IT_SKY) {
            nearest = (gl_bilerp_skies->integer == 0);
        } else {
            nearest = false;
        }

        if ((flags & IF_UPSCALED) && (gl_config.caps & QGL_CAP_TEXTURE_MAX_LEVEL)) {
            if (nearest) {
                qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
                qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            } else {
                qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
                qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            }
        } else {
            if (nearest) {
                qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            } else {
                qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            }
        }
    }

    if (gl_config.caps & QGL_CAP_TEXTURE_ANISOTROPY) {
        if (type == IT_WALL || type == IT_SKIN)
            qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, gl_filter_anisotropy);
        else
            qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, 1);
    }

    if (type == IT_WALL || type == IT_SKIN || (flags & IF_REPEAT)) {
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    } else if (gl_config.caps & QGL_CAP_TEXTURE_CLAMP_TO_EDGE) {
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    } else {
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    }
}

static const char gl_env_suf[6][2] = {
    "rt", "lf", "up", "dn", "bk", "ft"
};

// format: 2 byte aspect ratio, then 6 pairs of (s, t) offsets
static const byte gl_env_ofs[6][14] = {
    { 4, 3, 2, 1, 0, 1, 1, 0, 1, 2, 1, 1, 3, 1 },   // horizontal cross
    { 3, 4, 2, 1, 0, 1, 1, 0, 1, 2, 1, 1, 1, 3 },   // vertical cross
    { 6, 1, 0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0 },   // single row
    { 1, 6, 0, 0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5 },   // single column
    { 3, 2, 0, 0, 0, 1, 1, 0, 1, 1, 2, 0, 2, 1 },   // double row
    { 2, 3, 0, 0, 1, 0, 0, 1, 1, 1, 0, 2, 1, 2 },   // double column
};

static void GL_SetCubemapFilterAndRepeat(void)
{
    GLenum filter = gl_bilerp_skies->integer ? GL_LINEAR : GL_NEAREST;

    qglTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, filter);
    qglTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, filter);

    qglTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
}

#define PIX(x, y)   pic[(y) * n + (x)]

static void GL_RotateImageCW(uint32_t *pic, int n)
{
    for (int i = 0; i < n / 2; i++) {
        for (int j = i; j < n - i - 1; j++) {
            uint32_t temp             = PIX(i, j);
            PIX(i, j)                 = PIX(n - j - 1, i);
            PIX(n - j - 1, i)         = PIX(n - i - 1, n - j - 1);
            PIX(n - i - 1, n - j - 1) = PIX(j, n - i - 1);
            PIX(j, n - i - 1)         = temp;
        }
    }
}

static void GL_RotateImageCCW(uint32_t *pic, int n)
{
    for (int i = 0; i < n / 2; i++) {
        for (int j = i; j < n - i - 1; j++) {
            uint32_t temp             = PIX(i, j);
            PIX(i, j)                 = PIX(j, n - i - 1);
            PIX(j, n - i - 1)         = PIX(n - i - 1, n - j - 1);
            PIX(n - i - 1, n - j - 1) = PIX(n - j - 1, i);
            PIX(n - j - 1, i)         = temp;
        }
    }
}

#undef PIX

// upload one side of legacy skybox
static bool GL_UploadSkyboxSide(image_t *image, byte *pic)
{
    int width = image->upload_width;
    int height = image->upload_height;
    int i;

    // The faces may have different resolutions, but each must be square.
    if (width != height)
        return false;

    Q_assert(image->baselen >= 2);
    const char *s = image->name + image->baselen - 2;

    for (i = 0; i < 6; i++)
        if (!memcmp(s, gl_env_suf[i], 2))
            break;
    Q_assert(i < 6);
    upload_target = GL_TEXTURE_CUBE_MAP_POSITIVE_X + i;

    if (i == 2)
        GL_RotateImageCW((uint32_t *)pic, width);
    else if (i == 3)
        GL_RotateImageCCW((uint32_t *)pic, width);

    GL_ForceCubemap(TEXNUM_CUBEMAP_DEFAULT);
    GL_Upload32(pic, width, height, 0, image->type, image->flags, image);

    image->upload_width = upload_width;
    image->upload_height = upload_height;
    return true;
}

/*
 * Upload one Soldier of Fortune skybox face directly into TEXNUM_CUBEMAP_DEFAULT
 * by explicit com_env_suf face index (0=rt, 1=bk, 2=lf, 3=ft, 4=up, 5=dn),
 * avoiding filename-suffix assumptions and image-cache collisions when scripts
 * reuse a single texture (e.g. ny1) across multiple sides.
 */
bool GL_UploadSoFSkyFace(int com_face_index, const byte *rgba, int width, int height)
{
    static const int com_to_gl_face[6] = {
        0, /* rt -> +X (gl_env_suf[0]) */
        4, /* bk -> +Z (gl_env_suf[4]) */
        1, /* lf -> -X (gl_env_suf[1]) */
        5, /* ft -> -Z (gl_env_suf[5]) */
        2, /* up -> +Y (gl_env_suf[2]) */
        3  /* dn -> -Y (gl_env_suf[3]) */
    };

    if (!rgba || width <= 0 || height <= 0 || com_face_index < 0 || com_face_index >= 6)
        return false;

    int gl_face = com_to_gl_face[com_face_index];
    int side = max(width, height);
    byte *copy = FS_AllocTempMem((size_t)side * (size_t)side * 4u);
    if (!copy)
        return false;

    if (width == height) {
        memcpy(copy, rgba, (size_t)side * (size_t)side * 4u);
    } else {
        /* Nearest resample non-square sky face into a square cubemap side */
        for (int y = 0; y < side; y++) {
            int sy = (y * height) / side;
            for (int x = 0; x < side; x++) {
                int sx = (x * width) / side;
                memcpy(copy + ((size_t)y * side + x) * 4u,
                       rgba + ((size_t)sy * width + sx) * 4u, 4u);
            }
        }
    }

    if (gl_face == 2)
        GL_RotateImageCW((uint32_t *)copy, side);
    else if (gl_face == 3)
        GL_RotateImageCCW((uint32_t *)copy, side);

    upload_target = GL_TEXTURE_CUBE_MAP_POSITIVE_X + gl_face;
    GL_ForceCubemap(TEXNUM_CUBEMAP_DEFAULT);
    GL_SetCubemapFilterAndRepeat();
    GL_Upload32(copy, side, side, 0, IT_SKY, IF_CUBEMAP | IF_TURBULENT, R_SKYTEXTURE);
    upload_target = GL_TEXTURE_2D;

    FS_FreeTempMem(copy);
    return true;
}

static bool GL_UploadCubemap(image_t *image, byte *pic)
{
    int width = image->upload_width;
    int height = image->upload_height;
    const byte *ofs, *src;
    byte *buffer, *dst;
    int i, s, t, size;

    if (image->flags & IF_TURBULENT)
        return GL_UploadSkyboxSide(image, pic);

    // figure out layout from aspect ratio
    for (i = 0; i < q_countof(gl_env_ofs); i++) {
        ofs = gl_env_ofs[i];
        if (width * ofs[1] == height * ofs[0])
            break;
    }
    if (i == q_countof(gl_env_ofs))
        return false;

    qglGenTextures(1, &image->texnum);
    GL_ForceCubemap(image->texnum);
    GL_SetCubemapFilterAndRepeat();

    // need to make a copy here because of resampling
    size = width / ofs[0];
    buffer = FS_AllocTempMem(size * size * 4);

    ofs += 2;
    for (i = 0; i < 6; i++, ofs += 2) {
        s = ofs[0] * size;
        t = ofs[1] * size;
        src = pic + ((t * width) + s) * 4;
        dst = buffer;
        for (int j = 0; j < size; j++) {
            memcpy(dst, src, size * 4);
            src += width * 4;
            dst += size  * 4;
        }
        upload_target = GL_TEXTURE_CUBE_MAP_POSITIVE_X + i;
        GL_Upload32(buffer, size, size, 0, image->type, image->flags, image);
    }

    FS_FreeTempMem(buffer);
    return true;
}

static byte *GL_MipStreamDownsampleToCeiling(const byte *src, int src_w, int src_h,
                                             int ceil_dim, int *out_w, int *out_h)
{
    int w = src_w;
    int h = src_h;
    if ((w <= ceil_dim && h <= ceil_dim) || (w <= 1 && h <= 1)) {
        byte *buf = malloc((size_t)w * (size_t)h * 4u);
        if (!buf)
            return NULL;
        memcpy(buf, src, (size_t)w * (size_t)h * 4u);
        *out_w = w;
        *out_h = h;
        return buf;
    }

    /* Downsample the first mip step directly from src into a quarter-sized
     * buffer, then shrink any further mip steps in-place (dst index <= src
     * index in row-major order), avoiding 100% source duplication and extra
     * heap allocations. */
    int nw = max(w >> 1, 1);
    int nh = max(h >> 1, 1);
    byte *buf = malloc((size_t)nw * (size_t)nh * 4u);
    if (!buf)
        return NULL;

    const byte *in = src;
    for (;;) {
        for (int y = 0; y < nh; y++) {
            int sy0 = min(y * 2, h - 1);
            int sy1 = min(sy0 + 1, h - 1);
            for (int x = 0; x < nw; x++) {
                int sx0 = min(x * 2, w - 1);
                int sx1 = min(sx0 + 1, w - 1);
                const byte *p00 = in + ((size_t)sy0 * (size_t)w + (size_t)sx0) * 4u;
                const byte *p10 = in + ((size_t)sy0 * (size_t)w + (size_t)sx1) * 4u;
                const byte *p01 = in + ((size_t)sy1 * (size_t)w + (size_t)sx0) * 4u;
                const byte *p11 = in + ((size_t)sy1 * (size_t)w + (size_t)sx1) * 4u;
                byte *dst = buf + ((size_t)y * (size_t)nw + (size_t)x) * 4u;
                for (int c = 0; c < 4; c++) {
                    dst[c] = (byte)(((unsigned)p00[c] + p10[c] + p01[c] + p11[c] + 2u) >> 2);
                }
            }
        }
        w = nw;
        h = nh;
        if ((w <= ceil_dim && h <= ceil_dim) || (w <= 1 && h <= 1))
            break;
        in = buf;
        nw = max(w >> 1, 1);
        nh = max(h >> 1, 1);
    }

    *out_w = w;
    *out_h = h;
    return buf;
}

/*
================
IMG_Load
================
*/
void IMG_Load(image_t *image, byte *pic)
{
    byte    *src, *dst;
    int     i, s, t, maxlevel;
    int     width, height;

    if (image->flags & IF_CUBEMAP) {
        if (GL_UploadCubemap(image, pic))
            return;
        Com_WPrintf("%s has bad aspect ratio for cubemap\n", image->name);
        image->flags &= ~IF_CUBEMAP;
    }

    width = image->upload_width;
    height = image->upload_height;

    // load small pics onto the scrap
    if (image->type == IT_PIC && !(image->flags & (IF_SPECIAL | IF_NOSCRAP)) && width < 64 && height < 64 &&
        gl_noscrap->integer == 0 && Scrap_AllocBlock(width, height, &s, &t)) {
        src = pic;
        dst = &scrap_data[(t * SCRAP_BLOCK_WIDTH + s) * 4];
        for (i = 0; i < height; i++) {
            memcpy(dst, src, width * 4);
            src += width * 4;
            dst += SCRAP_BLOCK_WIDTH * 4;
        }

        image->texnum = TEXNUM_SCRAP;
        image->flags |= IF_SCRAP | IF_TRANSPARENT;
        image->sl = (s + 0.01f) / SCRAP_BLOCK_WIDTH;
        image->sh = (s + width - 0.01f) / SCRAP_BLOCK_WIDTH;
        image->tl = (t + 0.01f) / SCRAP_BLOCK_HEIGHT;
        image->th = (t + height - 0.01f) / SCRAP_BLOCK_HEIGHT;

        maxlevel = GL_UpscaleLevel(SCRAP_BLOCK_WIDTH, SCRAP_BLOCK_HEIGHT, IT_PIC, IF_SCRAP);
        if (maxlevel)
            image->flags |= IF_UPSCALED;

        scrap_dirty = true;
    } else {
        qglGenTextures(1, &image->texnum);
        GL_ForceTexture(TMU_TEXTURE, image->texnum);

        maxlevel = GL_UpscaleLevel(width, height, image->type, image->flags);
        const bool is_slot = (image >= &r_images[R_NUM_AUTO_IMG] &&
                              image < &r_images[MAX_RIMAGES]);
        const bool stream_eligible =
            R_MipStream_IsEnabled() && is_slot && !maxlevel &&
            !image->bindless_locked && image->name[0] && image->name[0] != '*' &&
            (image->type == IT_WALL || image->type == IT_SKIN) &&
            !(image->flags & (IF_CUBEMAP | IF_PERMANENT | IF_SCRAP | IF_SPECIAL | IF_CLASSIC_SKY));
        const int ceil_dim = R_MipStream_EntryCeiling();
        bool loaded_tail_only = false;

        if (stream_eligible && (width > ceil_dim || height > ceil_dim)) {
            int tw = 0, th = 0;
            byte *tail_pic = GL_MipStreamDownsampleToCeiling(pic, width, height, ceil_dim, &tw, &th);
            if (tail_pic) {
                GL_Upload32(tail_pic, tw, th, 0, image->type, image->flags, image);
                free(tail_pic);
                loaded_tail_only = true;
                uint32_t full_b = (uint32_t)min((uint64_t)width * (uint64_t)height * 16ULL / 3ULL,
                                                (uint64_t)UINT32_MAX);
                R_MipStream_RegisterTexture((qhandle_t)(image - r_images), image->name,
                                            width, height, upload_width, upload_height,
                                            upload_bytes, full_b, false);
            }
        }
        if (!loaded_tail_only) {
            if (maxlevel) {
                GL_Upscale32(pic, width, height, maxlevel, image->type, image->flags, image);
                image->flags |= IF_UPSCALED;
            } else {
                GL_Upload32(pic, width, height, maxlevel, image->type, image->flags, image);
            }
            if (stream_eligible) {
                R_MipStream_RegisterTexture((qhandle_t)(image - r_images), image->name,
                                            width, height, upload_width << maxlevel,
                                            upload_height << maxlevel, upload_bytes,
                                            upload_bytes, true);
            }
        }

        GL_SetFilterAndRepeat(image->type, image->flags);

        if (upload_alpha)
            image->flags |= IF_TRANSPARENT;
        image->upload_width = upload_width << maxlevel;     // after power of 2 and scales
        image->upload_height = upload_height << maxlevel;
        image->gpu_bytes = upload_bytes;
        image->sl = 0;
        image->sh = 1;
        image->tl = 0;
        image->th = 1;
    }
}

#define GL_MIP_ASYNC_SLOTS 2

typedef struct {
    bool              in_flight;
    qhandle_t         handle;
    char              name[MAX_QPATH];
    char              ext[16];
    void             *raw;
    size_t            raw_len;
    byte             *rgba;
    int               w;
    int               h;
    bool              ok;
    job_list_handle_t job;
} gl_mip_async_slot_t;

static gl_mip_async_slot_t gl_mip_async[GL_MIP_ASYNC_SLOTS];

static bool GL_MipStream_ExtIsWorkerSafe(const char *ext)
{
    if (!ext || !*ext)
        return false;
    return !Q_stricmp(ext, ".png") || !Q_stricmp(ext, ".tga") ||
           !Q_stricmp(ext, ".jpg") || !Q_stricmp(ext, ".jpeg") ||
           !Q_stricmp(ext, ".webp") || !Q_stricmp(ext, ".qoi");
}

static void GL_MipStream_WorkerDecode(void *user, uint32_t item_index, job_exec_ctx_t *ctx)
{
    gl_mip_async_slot_t *slot = (gl_mip_async_slot_t *)user;
    (void)item_index;
    (void)ctx;
    slot->ok = R_ImageCodec_DecodeMemoryMalloc(
        (const byte *)slot->raw, slot->raw_len, slot->ext,
        &slot->w, &slot->h, &slot->rgba, NULL);
}

static void GL_MipStream_CancelHandleAsync(qhandle_t handle)
{
    for (int i = 0; i < GL_MIP_ASYNC_SLOTS; i++) {
        gl_mip_async_slot_t *slot = &gl_mip_async[i];
        if (!slot->in_flight || slot->handle != handle)
            continue;
        Jobs_WaitList(slot->job);
        free(slot->raw);
        free(slot->rgba);
        memset(slot, 0, sizeof(*slot));
    }
}

void IMG_DrainMipStreaming(void)
{
    for (int i = 0; i < GL_MIP_ASYNC_SLOTS; i++) {
        gl_mip_async_slot_t *slot = &gl_mip_async[i];
        if (!slot->in_flight)
            continue;
        Jobs_WaitList(slot->job);
        free(slot->raw);
        free(slot->rgba);
        R_MipStream_CancelUpgrade(slot->handle);
        memset(slot, 0, sizeof(*slot));
    }
}

void IMG_TickMipStreaming(uint64_t frame_num)
{
    if (!R_MipStream_IsEnabled()) {
        IMG_DrainMipStreaming();
        return;
    }

    bool changed = false;

    /* 1. Retire completed PERF-12 async worker decodes on main thread */
    int active_async = 0;
    for (int i = 0; i < GL_MIP_ASYNC_SLOTS; i++) {
        gl_mip_async_slot_t *slot = &gl_mip_async[i];
        if (!slot->in_flight)
            continue;
        if (!Jobs_IsListComplete(slot->job)) {
            active_async++;
            continue;
        }
        Jobs_WaitList(slot->job);
        free(slot->raw);
        bool same_tex = false;
        bool uploaded = false;
        if (slot->handle >= R_NUM_AUTO_IMG && slot->handle < r_numImages) {
            image_t *img = &r_images[slot->handle];
            same_tex = (img->name[0] != '\0' && !Q_stricmp(img->name, slot->name));
            if (same_tex && slot->ok && slot->rgba && slot->w > 0 && slot->h > 0 &&
                img->texnum && !img->bindless_locked && !(img->flags & IF_SCRAP)) {
                GL_ForceTexture(TMU_TEXTURE, img->texnum);
                GL_Upload32(slot->rgba, slot->w, slot->h, 0, img->type, img->flags, img);
                GL_SetFilterAndRepeat(img->type, img->flags);
                img->upload_width = upload_width;
                img->upload_height = upload_height;
                img->gpu_bytes = upload_bytes;
                uploaded = true;
                changed = true;
            }
        }
        free(slot->rgba);
        if (same_tex) {
            if (uploaded) {
                R_MipStream_MarkFullResident(slot->handle, frame_num);
            } else if (!slot->ok || r_images[slot->handle].bindless_locked) {
                R_MipStream_UnregisterTexture(slot->handle);
            } else {
                R_MipStream_CancelUpgradeWithBackoff(slot->handle, frame_num);
            }
        }
        memset(slot, 0, sizeof(*slot));
    }

    /* 2. Dispatch up to GL_MIP_ASYNC_SLOTS budget-gated upgrades per frame */
    const uint64_t budget = R_MipStream_GetBudgetBytes();
    for (int step = active_async; step < GL_MIP_ASYNC_SLOTS; step++) {
        qhandle_t h = 0;
        char name[MAX_QPATH];
        if (!R_MipStream_PopNextUpgradeBudgeted(budget, frame_num, &h, name, sizeof(name))) {
            break;
        }
        if (h < R_NUM_AUTO_IMG || h >= r_numImages) {
            R_MipStream_CancelUpgrade(h);
            continue;
        }
        image_t *img = &r_images[h];
        if (!img->name[0] || !img->texnum || img->bindless_locked || (img->flags & IF_SCRAP)) {
            R_MipStream_UnregisterTexture(h);
            continue;
        }

        const char *ext = COM_FileExtension(img->name);
        if (Jobs_IsThreaded() && GL_MipStream_ExtIsWorkerSafe(ext)) {
            gl_mip_async_slot_t *free_slot = NULL;
            for (int s = 0; s < GL_MIP_ASYNC_SLOTS; s++) {
                if (!gl_mip_async[s].in_flight) {
                    free_slot = &gl_mip_async[s];
                    break;
                }
            }
            if (free_slot) {
                void *raw = NULL;
                int raw_len = FS_LoadFile(img->name, &raw);
                if (raw && raw_len > 0) {
                    /* Detach from TAG_FILESYSTEM before handing to worker thread (safe across FS_Restart) */
                    void *raw_copy = malloc((size_t)raw_len);
                    if (raw_copy) {
                        memcpy(raw_copy, raw, (size_t)raw_len);
                    }
                    FS_FreeFile(raw);
                    if (raw_copy) {
                        memset(free_slot, 0, sizeof(*free_slot));
                        free_slot->handle = h;
                        Q_strlcpy(free_slot->name, img->name, sizeof(free_slot->name));
                        Q_strlcpy(free_slot->ext, ext, sizeof(free_slot->ext));
                        free_slot->raw = raw_copy;
                        free_slot->raw_len = (size_t)raw_len;
                        job_item_desc_t item = {
                            .fn = GL_MipStream_WorkerDecode,
                            .user = free_slot,
                        };
                        job_list_desc_t desc = {
                            .name = "gl_mip_decode",
                            .priority = JOB_PRIORITY_LOW,
                            .items = &item,
                            .item_count = 1u,
                        };
                        if (Jobs_SubmitList(&desc, &free_slot->job) == JOB_SUBMIT_OK) {
                            free_slot->in_flight = true;
                            continue;
                        }
                        free(raw_copy);
                        memset(free_slot, 0, sizeof(*free_slot));
                    }
                } else if (raw) {
                    FS_FreeFile(raw);
                }
            }
        }

        /* Synchronous fallback for legacy formats (.wal/.pcx/.lmp) or single-threaded mode */
        byte *full_pic = NULL;
        int fw = 0, fh = 0;
        if (IMG_DecodeImageForStreaming(img, &full_pic, &fw, &fh)) {
            GL_ForceTexture(TMU_TEXTURE, img->texnum);
            GL_Upload32(full_pic, fw, fh, 0, img->type, img->flags, img);
            GL_SetFilterAndRepeat(img->type, img->flags);
            img->upload_width = upload_width;
            img->upload_height = upload_height;
            img->gpu_bytes = upload_bytes;
            IMG_FreePixels(full_pic);
            R_MipStream_MarkFullResident(h, frame_num);
            changed = true;
        } else {
            R_MipStream_CancelUpgradeWithBackoff(h, frame_num);
        }
    }

    /* 3. Enforce r_textureMemoryLimit via LRU demotion to tail mips */
    qhandle_t demoted[8];
    uint32_t dcnt = R_MipStream_EnforceBudget(budget, frame_num, demoted, 8u);
    const int ceil_dim = R_MipStream_EntryCeiling();
    for (uint32_t i = 0; i < dcnt; i++) {
        qhandle_t h = demoted[i];
        if (h < R_NUM_AUTO_IMG || h >= r_numImages)
            continue;
        image_t *img = &r_images[h];
        if (!img->name[0] || !img->texnum || img->bindless_locked || (img->flags & IF_SCRAP)) {
            if (img->bindless_locked)
                R_MipStream_UnregisterTexture(h);
            continue;
        }
        byte *full_pic = NULL;
        int fw = 0, fh = 0;
        if (IMG_DecodeImageForStreaming(img, &full_pic, &fw, &fh)) {
            int tw = 0, th = 0;
            byte *tail_pic = GL_MipStreamDownsampleToCeiling(full_pic, fw, fh, ceil_dim, &tw, &th);
            IMG_FreePixels(full_pic);
            if (tail_pic) {
                GL_ForceTexture(TMU_TEXTURE, img->texnum);
                GL_Upload32(tail_pic, tw, th, 0, img->type, img->flags, img);
                GL_SetFilterAndRepeat(img->type, img->flags);
                img->upload_width = upload_width;
                img->upload_height = upload_height;
                img->gpu_bytes = upload_bytes;
                free(tail_pic);
                changed = true;
            }
        }
    }
    if (changed) {
        IMG_UpdateAssetResidency(0);
    }
}

/*
================
IMG_LoadCompressed (PERF-08 / PERF-11)

Uploads a pre-compressed BC1-BC7 mip chain directly via glCompressedTexImage2D,
avoiding CPU block decompression, RGBA expansion, and mipmap generation.
Returns false if the GPU lacks the format extension or CPU post-processing is
required, so the caller cleanly falls back to software RGBA decode.
================
*/
static GLenum GL_CompressedFormatForImg(r_tex_compressed_fmt_t fmt, bool use_srgb)
{
    switch (fmt) {
    case R_TEX_FMT_BC1_RGB:
        if (!(gl_config.caps & QGL_CAP_COMPRESSED_S3TC))
            return 0;
        return use_srgb ? GL_COMPRESSED_SRGB_S3TC_DXT1_EXT : GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
    case R_TEX_FMT_BC1_RGBA:
        if (!(gl_config.caps & QGL_CAP_COMPRESSED_S3TC))
            return 0;
        return use_srgb ? GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT : GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
    case R_TEX_FMT_BC2:
        if (!(gl_config.caps & QGL_CAP_COMPRESSED_S3TC))
            return 0;
        return use_srgb ? GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT : GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
    case R_TEX_FMT_BC3:
        if (!(gl_config.caps & QGL_CAP_COMPRESSED_S3TC))
            return 0;
        return use_srgb ? GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT : GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
    case R_TEX_FMT_BC4_UNORM:
        return (gl_config.caps & QGL_CAP_COMPRESSED_RGTC) ? GL_COMPRESSED_RED_RGTC1 : 0;
    case R_TEX_FMT_BC5_UNORM:
        return (gl_config.caps & QGL_CAP_COMPRESSED_RGTC) ? GL_COMPRESSED_RG_RGTC2 : 0;
    case R_TEX_FMT_BC6H_UF16:
        return (gl_config.caps & QGL_CAP_COMPRESSED_BPTC) ? GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT : 0;
    case R_TEX_FMT_BC6H_SF16:
        return (gl_config.caps & QGL_CAP_COMPRESSED_BPTC) ? GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT : 0;
    case R_TEX_FMT_BC7:
        if (!(gl_config.caps & QGL_CAP_COMPRESSED_BPTC))
            return 0;
        return use_srgb ? GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM : GL_COMPRESSED_RGBA_BPTC_UNORM;
    default:
        return 0;
    }
}

bool IMG_LoadCompressed(image_t *image, const r_compressed_image_t *cimg)
{
    if (!image || !cimg || !cimg->data || cimg->mip_count == 0)
        return false;
    if (!r_gpu_compressed_textures || !r_gpu_compressed_textures->integer)
        return false;
    if (!qglCompressedTexImage2D)
        return false;
    if (image->flags & (IF_CUBEMAP | IF_CLASSIC_SKY))
        return false;
    // If CPU texture post-processing (desaturation, invert, or legacy gamma/intensity bake)
    // is active on this material, fall back to uncompressed RGBA path so color matches exactly.
    if (gl_invert && gl_invert->integer && !(image->flags & IF_TURBULENT) &&
        (image->type == IT_WALL || image->type == IT_SKIN))
        return false;
    if (colorscale != 1.0f && image->type == IT_WALL &&
        !(image->flags & (IF_TURBULENT | IF_NO_COLOR_ADJUST)))
        return false;
    if (lightscale && !(image->flags & IF_TURBULENT) &&
        (image->type == IT_WALL || image->type == IT_SKIN))
        return false;

    const bool use_srgb = GL_UseSrgbFormat(image->type, image->flags);
    const GLenum gl_fmt = GL_CompressedFormatForImg(cimg->format, use_srgb);
    if (!gl_fmt)
        return false;

    uint32_t start_mip = 0;
    if (gl_should_picmip(image->type, image)) {
        cvar_t *picmip = r_picmip ? r_picmip : gl_picmip;
        int shift = picmip ? Cvar_ClampInteger(picmip, 0, 31) : 0;
        if (shift > 0 && cimg->mip_count > 1) {
            start_mip = min((uint32_t)shift, cimg->mip_count - 1u);
        } else if (shift > 0) {
            // Single-mip compressed texture cannot be picmipped without decode.
            return false;
        }
    }

    while (start_mip + 1u < cimg->mip_count &&
           ((int)cimg->mips[start_mip].width > gl_config.max_texture_size ||
            (int)cimg->mips[start_mip].height > gl_config.max_texture_size)) {
        start_mip++;
    }

    if ((int)cimg->mips[start_mip].width > gl_config.max_texture_size ||
        (int)cimg->mips[start_mip].height > gl_config.max_texture_size) {
        return false;
    }

    // Wall/skin textures require either a full pre-authored mip chain or GL_TEXTURE_MAX_LEVEL
    // support so mipmap filtering never samples incomplete levels.
    const uint32_t uploaded_mips = cimg->mip_count - start_mip;
    if ((image->type == IT_WALL || image->type == IT_SKIN) &&
        uploaded_mips == 1 && !(gl_config.caps & QGL_CAP_TEXTURE_MAX_LEVEL)) {
        return false;
    }

    // Legacy NPOT restriction: fall back to CPU resample if GPU lacks NPOT support.
    const uint32_t base_w = cimg->mips[start_mip].width;
    const uint32_t base_h = cimg->mips[start_mip].height;
    if (!(gl_config.caps & QGL_CAP_TEXTURE_NON_POWER_OF_TWO) &&
        ((base_w & (base_w - 1u)) || (base_h & (base_h - 1u)))) {
        return false;
    }

    const bool check_err = (sizeof(void *) == 4) ||
        (gl_showerrors && gl_showerrors->integer > 1) ||
        (Com_MemBudget_GetLiveState(NULL, NULL) != MEM_PRESSURE_NORMAL);
    if (check_err)
        GL_ClearErrors();
    qglGenTextures(1, &image->texnum);
    GL_ForceTexture(TMU_TEXTURE, image->texnum);

    uint64_t total_bytes = 0;
    for (uint32_t m = 0; m < uploaded_mips; m++) {
        const r_tex_mip_level_t *mip = &cimg->mips[start_mip + m];
        qglCompressedTexImage2D(GL_TEXTURE_2D, (GLint)m, gl_fmt,
                                (GLsizei)mip->width, (GLsizei)mip->height,
                                0, (GLsizei)mip->size,
                                cimg->data + mip->offset);
        total_bytes += (uint64_t)mip->size;
    }

    if (gl_config.caps & QGL_CAP_TEXTURE_MAX_LEVEL) {
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (GLint)(uploaded_mips - 1u));
    }

    if (check_err && GL_ShowErrors("IMG_LoadCompressed")) {
        GL_ForceTexture(TMU_TEXTURE, 0);
        qglDeleteTextures(1, &image->texnum);
        image->texnum = 0;
        return false;
    }

    if (cimg->has_alpha)
        image->flags |= IF_TRANSPARENT;
    else
        image->flags |= IF_OPAQUE;

    GL_SetFilterAndRepeat(image->type, image->flags);

    image->width = (uint16_t)cimg->width;
    image->height = (uint16_t)cimg->height;
    image->upload_width = (uint16_t)base_w;
    image->upload_height = (uint16_t)base_h;
    image->gpu_bytes = (uint32_t)min(total_bytes, (uint64_t)UINT32_MAX);
    image->sl = 0;
    image->sh = 1;
    image->tl = 0;
    image->th = 1;

    c.texUploads++;
    c.textureUploadBytes += total_bytes;
    return true;
}

void IMG_Unload(image_t *image)
{
    GL_PBR_ReleaseImageTextures(image);
    R_Material_UnregisterHandle((qhandle_t)(image - r_images));
    if (image >= &r_images[R_NUM_AUTO_IMG] && image < &r_images[MAX_RIMAGES]) {
        const qhandle_t handle = (qhandle_t)(image - r_images);
        GL_MipStream_CancelHandleAsync(handle);
        R_MipStream_UnregisterTexture(handle);
    }

    if ((image->texnum || image->texnum2) && !(image->flags & IF_SCRAP)) {
        GLuint tex[2];
        int count = 0;
        if (image->texnum)
            tex[count++] = image->texnum;
        if (image->texnum2)
            tex[count++] = image->texnum2;

        // invalidate bindings
        for (int i = 0; i < MAX_TMUS; i++) {
            for (int j = 0; j < count; j++) {
                if (gls.texnums[i] == tex[j])
                    gls.texnums[i] = 0;
            }
        }

        if (image->texnum && gls.texnumcube == image->texnum)
            gls.texnumcube = 0;

        qglDeleteTextures(count, tex);
        image->texnum = image->texnum2 = 0;
        image->bindless_locked = false;
    }
}

// for screenshots
int IMG_ReadPixels(screenshot_t *s)
{
    int format = gl_config.ver_es ? GL_RGBA : GL_RGB;
    int align = 4, bpp = format == GL_RGBA ? 4 : 3;
    const int read_w = R_PhysicalWidth();
    const int read_h = R_PhysicalHeight();

    if (read_w < 1 || read_h < 1)
        return Q_ERR(EINVAL);

    qglGetIntegerv(GL_PACK_ALIGNMENT, &align);

    if (read_w > (INT_MAX - align + 1) / bpp)
        return Q_ERR(EOVERFLOW);

    int rowbytes = Q_ALIGN(read_w * bpp, align);

    if (read_h > INT_MAX / rowbytes)
        return Q_ERR(EOVERFLOW);

    int buf_size = rowbytes * read_h;

    s->bpp = bpp;
    s->rowbytes = rowbytes;
    s->pixels = R_Malloc(buf_size);
    s->width = read_w;
    s->height = read_h;

    GL_ClearErrors();

    if (qglReadnPixels)
        qglReadnPixels(0, 0, read_w, read_h,
                       format, GL_UNSIGNED_BYTE, buf_size, s->pixels);
    else
        qglReadPixels(0, 0, read_w, read_h,
                      format, GL_UNSIGNED_BYTE, s->pixels);

    if (GL_ShowErrors("Failed to read pixels"))
        return Q_ERR_FAILURE;

    return Q_ERR_SUCCESS;
}

bool IMG_ReadLinearFloatPixels(int *out_width, int *out_height, float **out_rgb_floats)
{
    if (!out_width || !out_height || !out_rgb_floats)
        return false;
    *out_width = 0;
    *out_height = 0;
    *out_rgb_floats = NULL;

    /* Prefer reading linear FP16/FP32 scene FBO directly when HDR scene is live on desktop GL. */
    if (!gl_config.ver_es && gl_static.use_shaders && gl_static.hdr_active &&
        glr.framebuffer_ok && glr.framebuffer_width > 0 && glr.framebuffer_height > 0) {
        const int w = glr.framebuffer_width;
        const int h = glr.framebuffer_height;
        float *rgb = R_Malloc((size_t)w * (size_t)h * 3u * sizeof(float));
        GLuint read_fbo = (gl_static.postfx_msaa_samples > 0) ? FBO_SCENE_RESOLVE : FBO_SCENE;
        GLint prev_read = 0;
        qglGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev_read);
        qglBindFramebuffer(GL_READ_FRAMEBUFFER, read_fbo);
        qglPixelStorei(GL_PACK_ALIGNMENT, 1);
        GL_ClearErrors();
        qglReadPixels(0, 0, w, h, GL_RGB, GL_FLOAT, rgb);
        qglBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)prev_read);
        if (!GL_ShowErrors("IMG_ReadLinearFloatPixels")) {
            /* If running legacy pipeline, scene FBO holds display-referred sRGB-like radiance;
             * linearize so the diagnostic .pfm is always linear-light RGB. */
            if (!GL_IsLinearPipeline()) {
                const size_t n = (size_t)w * (size_t)h * 3u;
                for (size_t i = 0; i < n; i++)
                    rgb[i] = R_Hdr_SrgbToLinear(max(rgb[i], 0.0f));
            }
            *out_width = w;
            *out_height = h;
            *out_rgb_floats = rgb;
            return true;
        }
        Z_Free(rgb);
    }

    /* Fallback: read backbuffer SDR pixels and decode exact IEC 61966-2-1 EOTF. */
    screenshot_t s;
    memset(&s, 0, sizeof(s));
    if (IMG_ReadPixels(&s) < 0 || !s.pixels || s.width <= 0 || s.height <= 0) {
        Z_Free(s.pixels);
        return false;
    }
    float *rgb = R_Malloc((size_t)s.width * (size_t)s.height * 3u * sizeof(float));
    GL_EnsureSrgbLut();
    for (int y = 0; y < s.height; y++) {
        const byte *row = s.pixels + (size_t)y * (size_t)s.rowbytes;
        float *dst = rgb + (size_t)y * (size_t)s.width * 3u;
        for (int x = 0; x < s.width; x++) {
            dst[x * 3 + 0] = gl_srgb_to_lin_lut[row[x * s.bpp + 0]];
            dst[x * 3 + 1] = gl_srgb_to_lin_lut[row[x * s.bpp + 1]];
            dst[x * 3 + 2] = gl_srgb_to_lin_lut[row[x * s.bpp + 2]];
        }
    }
    Z_Free(s.pixels);
    *out_width = s.width;
    *out_height = s.height;
    *out_rgb_floats = rgb;
    return true;
}

static void GL_BuildIntensityTable(void)
{
    int i, j;
    float f = Cvar_ClampValue(gl_intensity, 1, 5);

    if (gl_static.use_shaders || f == 1.0f) {
        for (i = 0; i < 256; i++)
            intensitytable[i] = i;
        j = 255;
    } else {
        for (i = 0; i < 256; i++)
            intensitytable[i] = min(i * f, 255);
        j = 255.0f / f;
    }

    gl_static.inverse_intensity_33 = COLOR_RGBA(j, j, j, 85).u32;
    gl_static.inverse_intensity_66 = COLOR_RGBA(j, j, j, 170).u32;
    gl_static.inverse_intensity_100 = COLOR_RGB(j, j, j).u32;
}

static void GL_BuildGammaTables(void)
{
    int i;
    float g = gl_gamma ? R_Gamma_Clamp(gl_gamma->value) : 1.0f;
    int shift = gl_static.overbright_bits;
    bool apply_table_gamma = (r_config.flags & QVF_GAMMARAMP) ||
                             !gl_static.use_shaders;

    R_Gamma_BuildTable8(apply_table_gamma ? g : 1.0f, shift, gammatable);
    for (i = 0; i < 256; i++) {
        gammaintensitytable[i] = intensitytable[gammatable[i]];
    }
}

float GL_GetDisplayGamma(void)
{
    if (!gl_static.use_shaders || (r_config.flags & QVF_GAMMARAMP) || !gl_gamma)
        return 1.0f;
    return R_Gamma_Clamp(gl_gamma->value);
}

static void gl_gamma_changed(cvar_t *self)
{
    GL_BuildGammaTables();
    if (vid && vid->update_gamma)
        vid->update_gamma(gammatable);
}

static void gl_gamma_alias_changed(cvar_t *self)
{
    if (self && (r_config.flags & QVF_GAMMARAMP))
        gl_gamma_changed(self);
}

static void gl_gamma_alias_register(void)
{
    R_CvarSync_Register(gl_gamma, vid_gamma_legacy, gl_gamma_alias_changed);
}

void GL_RebuildGammaTables(void)
{
    if (!gl_gamma)
        return;

    gl_gamma_changed(gl_gamma);
}

static void GL_InitDefaultTexture(void)
{
    int i, j;
    byte pixels[32 * 32 * 4];
    byte *dst;
    image_t *ntx;

    dst = pixels;
    for (i = 0; i < 32; i++) {
        for (j = 0; j < 32; j++) {
            int c = ((i < 16 && j < 16) || (i > 16 && j > 16)) ? 255 : 0;
            dst[0] = c;
            dst[1] = 0;
            dst[2] = c;
            dst[3] = 255;
            dst += 4;
        }
    }

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_DEFAULT);
    GL_Upload32(pixels, 32, 32, 0, IT_WALL, IF_TURBULENT, NULL);
    GL_SetFilterAndRepeat(IT_WALL, IF_TURBULENT);

    // fill in notexture image
    ntx = R_NOTEXTURE;
    Q_strlcpy(ntx->name, "NOTEXTURE", sizeof(ntx->name));
    ntx->width = ntx->upload_width = 32;
    ntx->height = ntx->upload_height = 32;
    ntx->type = IT_WALL;
    ntx->flags = 0;
    ntx->texnum = TEXNUM_DEFAULT;
    ntx->sl = 0;
    ntx->sh = 1;
    ntx->tl = 0;
    ntx->th = 1;
}

static void GL_InitParticleTexture(void)
{
    byte pixels[16 * 16 * 4];
    int flags = IF_TRANSPARENT;

    const int pstyle = r_particles_style
        ? R_Particles_ClampStyle(r_particles_style->integer)
        : R_PARTICLES_CLASSIC;
    if (pstyle == R_PARTICLES_SOFT || pstyle == R_PARTICLES_ENHANCED) {
        R_Particle_GenerateBasicRGBA(R_PARTICLES_SOFT, pixels);
    } else {
        int shape = gl_partshape ? Cvar_ClampInteger(gl_partshape, 0, 2) : 0;
        if (shape == 0 || shape == 2) {
            byte *dst = pixels;
            for (int i = 0; i < 16; i++) {
                for (int j = 0; j < 16; j++) {
                    float x = j - 16 / 2 + 0.5f;
                    float y = i - 16 / 2 + 0.5f;
                    float f = sqrtf(x * x + y * y);
                    f = 1.0f - f / ((16 - shape) / 2 - 0.5f);
                    f *= 1 << shape;
                    dst[0] = 255;
                    dst[1] = 255;
                    dst[2] = 255;
                    dst[3] = (byte)(255 * Q_clipf(f, 0, 1 - shape * 0.2f));
                    dst += 4;
                }
            }
        } else {
            flags |= IF_NEAREST;
            R_Particle_GenerateBasicRGBA(R_PARTICLES_CLASSIC, pixels);
        }
    }

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PARTICLE);
    GL_Upload32(pixels, 16, 16, 0, IT_SPRITE, flags, NULL);
    GL_SetFilterAndRepeat(IT_SPRITE, flags);
}

void GL_UpdateParticleTexture(void)
{
    if (!TEXNUM_PARTICLE)
        return;
    GL_InitParticleTexture();
}

void GL_EnsureDecalAtlas(void)
{
    if (gl_static.decal_atlas_uploaded || !TEXNUM_DECAL_ATLAS)
        return;
    byte *rgba = R_Malloc(R_DECAL_ATLAS_WIDTH * R_DECAL_ATLAS_HEIGHT * 4);
    R_Decal_GenerateAtlasRGBA(rgba);
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_DECAL_ATLAS);
    GL_Upload32(rgba, R_DECAL_ATLAS_WIDTH, R_DECAL_ATLAS_HEIGHT, 0,
                IT_SPRITE, IF_TRANSPARENT, NULL);
    GL_SetFilterAndRepeat(IT_SPRITE, IF_TRANSPARENT);
    Z_Free(rgba);
    gl_static.decal_atlas_uploaded = true;
}

void GL_EnsureParticleAtlas(void)
{
    if (gl_static.particle_atlas_uploaded || !TEXNUM_PARTICLE_ATLAS)
        return;
    byte *rgba = R_Malloc(R_PARTICLE_ATLAS_WIDTH * R_PARTICLE_ATLAS_HEIGHT * 4);
    R_Particle_GenerateEnhancedAtlasRGBA(rgba);
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PARTICLE_ATLAS);
    GL_Upload32(rgba, R_PARTICLE_ATLAS_WIDTH, R_PARTICLE_ATLAS_HEIGHT, 0,
                IT_SPRITE, IF_TRANSPARENT, NULL);
    GL_SetFilterAndRepeat(IT_SPRITE, IF_TRANSPARENT);
    Z_Free(rgba);
    gl_static.particle_atlas_uploaded = true;
}

void GL_EnsureLiquidAtlas(void)
{
    if (gl_static.liquid_atlas_uploaded || !TEXNUM_LIQUID_ATLAS || !qglTexImage3D)
        return;
    int dim = 0, layers = 0;
    const byte *rgba = R_Liquids_GetProceduralAtlasRgba(&dim, &layers);
    if (!rgba || dim <= 0 || layers <= 0)
        return;

    GL_ActiveTexture(TMU_LIQUID_ATLAS);
    qglBindTexture(GL_TEXTURE_2D_ARRAY, TEXNUM_LIQUID_ATLAS);
    qglTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, dim, dim, layers, 0,
                  GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    if (qglGenerateMipmap) {
        qglGenerateMipmap(GL_TEXTURE_2D_ARRAY);
        qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    } else {
        qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }
    qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
    qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
    if (gl_config.caps & QGL_CAP_TEXTURE_ANISOTROPY) {
        qglTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY,
                         min(gl_filter_anisotropy, 4.0f));
    }
    GL_BindSampler(TMU_LIQUID_ATLAS, 0);
    gls.texnums[TMU_LIQUID_ATLAS] = 0;
    gl_static.liquid_atlas_uploaded = true;
}

void GL_EnsureLiquidRippleTexture(void)
{
    if (!TEXNUM_LIQUID_RIPPLE)
        return;

    int dim = 0;
    uint32_t gen = 0;
    const byte *rgba = R_Liquids_WantsInteractiveRipples()
        ? R_Liquids_GetRippleTextureData(&dim, &gen)
        : NULL;

    if (!rgba || dim <= 0) {
        if (gl_static.liquid_ripple_dim == 1)
            return;
        static const byte flat[4] = { 128, 128, 128, 0 };
        GL_ForceTexture(TMU_LIQUID_RIPPLE, TEXNUM_LIQUID_RIPPLE);
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, flat);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl_static.liquid_ripple_dim = 1;
        gl_static.liquid_ripple_gen = 0;
        return;
    }

    if (gl_static.liquid_ripple_dim == dim && gl_static.liquid_ripple_gen == gen)
        return;

    GL_ForceTexture(TMU_LIQUID_RIPPLE, TEXNUM_LIQUID_RIPPLE);
    if (gl_static.liquid_ripple_dim != dim) {
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, dim, dim, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl_static.liquid_ripple_dim = dim;
    } else {
        qglTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, dim, dim, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
    gl_static.liquid_ripple_gen = gen;
}

void GL_EnsureLiquidHazeTexture(void)
{
    if (!TEXNUM_LIQUID_HAZE)
        return;

    int dim = 0;
    uint32_t gen = 0;
    vec4_t grid, params;
    const byte *rgba = R_Liquids_GetLavaHeatHazeData(&dim, &gen, grid, params);

    if (!rgba || dim <= 0) {
        if (gl_static.liquid_haze_dim == 1)
            return;
        static const byte zero_px[4] = { 0, 0, 0, 0 };
        GL_ForceTexture(TMU_LIQUID_HAZE, TEXNUM_LIQUID_HAZE);
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero_px);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl_static.liquid_haze_dim = 1;
        gl_static.liquid_haze_gen = 0;
        return;
    }

    if (gl_static.liquid_haze_dim == dim && gl_static.liquid_haze_gen == gen)
        return;

    GL_ForceTexture(TMU_LIQUID_HAZE, TEXNUM_LIQUID_HAZE);
    if (gl_static.liquid_haze_dim != dim) {
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, dim, dim, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl_static.liquid_haze_dim = dim;
    } else {
        qglTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, dim, dim, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
    gl_static.liquid_haze_gen = gen;
}

static GLuint gl_efx_texnum_for_kind(r_fx_atlas_kind_t kind)
{
    switch (kind) {
    case R_FX_ATLAS_MAIN_COLOR:   return TEXNUM_FX_ATLAS_COLOR;
    case R_FX_ATLAS_MAIN_NORMAL:  return TEXNUM_FX_ATLAS_NORMAL;
    case R_FX_ATLAS_GORE_COLOR:   return TEXNUM_GORE_ATLAS_COLOR;
    case R_FX_ATLAS_GORE_NORMAL:  return TEXNUM_GORE_ATLAS_NORMAL;
    case R_FX_ATLAS_BLOOD_COLOR:  return TEXNUM_BLOOD_ATLAS_COLOR;
    case R_FX_ATLAS_BLOOD_NORMAL: return TEXNUM_BLOOD_ATLAS_NORMAL;
    case R_FX_ATLAS_DECAL_COLOR:  return TEXNUM_IMPACT_DECAL_ATLAS;
    default:                      return 0;
    }
}

static uint64_t gl_efx_slot_vram[R_FX_ATLAS_COUNT];

void GL_ReleaseEnhancedFXAtlases(void)
{
    bool released = false;
    for (int i = 0; i < R_FX_ATLAS_COUNT; i++) {
        GLuint tex = gl_efx_texnum_for_kind((r_fx_atlas_kind_t)i);
        if (tex && (gl_static.efx_atlas_gen[i] != 0 || gl_efx_slot_vram[i] != 0)) {
            GL_ForceTexture(TMU_TEXTURE, tex);
            qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 0, 0, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            gl_static.efx_atlas_gen[i] = 0;
            gl_efx_slot_vram[i] = 0;
            released = true;
        }
    }
    gl_static.efx_atlas_vram_bytes = 0;
    R_EnhancedFX_ReportAtlasVram(0);
    if (released) {
        IMG_UpdateAssetResidency(0);
    }
}

static bool gl_efx_upload_atlas_slot(r_fx_atlas_kind_t kind, int req_dim, bool want_aniso)
{
    GLuint tex = gl_efx_texnum_for_kind(kind);
    if (!tex)
        return false;

    const uint32_t peek_gen = R_EnhancedFX_Atlas_PeekGeneration(kind, req_dim);
    if (peek_gen != 0u && gl_static.efx_atlas_gen[kind] == peek_gen &&
        gl_efx_slot_vram[kind] > 0) {
        return false;
    }

    int w = 0, h = 0;
    uint32_t gen = 0;
    const byte *rgba = R_EnhancedFX_Atlas_Acquire(kind, req_dim, &w, &h, &gen);
    if (!rgba || w <= 0 || h <= 0 || gen == 0)
        return false;

    if (gl_static.efx_atlas_gen[kind] == gen && gl_efx_slot_vram[kind] > 0)
        return false;

    /* Clamp to GL max texture size while keeping power-of-two if needed */
    const bool use_mips = (qglGenerateMipmap != NULL);
    GL_ForceTexture(TMU_TEXTURE, tex);
    qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    if (use_mips) {
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 3);
        qglGenerateMipmap(GL_TEXTURE_2D);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    } else {
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (want_aniso && (gl_config.caps & QGL_CAP_TEXTURE_ANISOTROPY)) {
        qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY,
                         min(gl_filter_anisotropy, 4.0f));
    }

    gl_static.efx_atlas_gen[kind] = gen;
    uint64_t bytes = (uint64_t)w * (uint64_t)h * 4ULL;
    if (use_mips)
        bytes = (bytes * 4ULL) / 3ULL;
    gl_efx_slot_vram[kind] = bytes;

    uint64_t total_vram = 0;
    for (int i = 0; i < R_FX_ATLAS_COUNT; i++)
        total_vram += gl_efx_slot_vram[i];
    gl_static.efx_atlas_vram_bytes = total_vram;
    R_EnhancedFX_ReportAtlasVram(total_vram);
    IMG_UpdateAssetResidency(0);
    return true;
}

void GL_EnsureEnhancedFXAtlases(bool need_main, bool need_gore,
                                bool need_blood, bool need_impact_decal)
{
    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    if (!cfg.enabled) {
        if (gl_static.efx_atlas_vram_bytes > 0)
            GL_ReleaseEnhancedFXAtlases();
        return;
    }

    bool any_uploaded = false;
    if (need_main) {
        any_uploaded |= gl_efx_upload_atlas_slot(R_FX_ATLAS_MAIN_COLOR, cfg.fx_atlas_dim, false);
        any_uploaded |= gl_efx_upload_atlas_slot(R_FX_ATLAS_MAIN_NORMAL, cfg.fx_atlas_dim, false);
    }
    if (need_gore && cfg.gore_enabled) {
        any_uploaded |= gl_efx_upload_atlas_slot(R_FX_ATLAS_GORE_COLOR, cfg.gore_atlas_dim, false);
        any_uploaded |= gl_efx_upload_atlas_slot(R_FX_ATLAS_GORE_NORMAL, cfg.gore_atlas_dim, false);
    }
    if (need_blood && (cfg.gore_enabled || R_BloodDecals_HasPaint())) {
        const int bdim = cfg.blood_atlas_dim > 0 ? cfg.blood_atlas_dim : cfg.fx_atlas_dim;
        any_uploaded |= gl_efx_upload_atlas_slot(R_FX_ATLAS_BLOOD_COLOR, bdim, true);
        any_uploaded |= gl_efx_upload_atlas_slot(R_FX_ATLAS_BLOOD_NORMAL, bdim, true);
    }
    if (need_impact_decal) {
        any_uploaded |= gl_efx_upload_atlas_slot(R_FX_ATLAS_DECAL_COLOR, cfg.decal_atlas_dim, true);
    }
    if (any_uploaded) {
        R_EnhancedFX_Atlas_ReleaseCpuPixels();
    }
}

static void GL_InitWhiteImage(void)
{
    uint32_t pixel;

    pixel = COLOR_WHITE.u32;
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_WHITE);
    GL_Upload32((byte *)&pixel, 1, 1, 0, IT_SPRITE, IF_REPEAT | IF_NEAREST, NULL);
    GL_SetFilterAndRepeat(IT_SPRITE, IF_REPEAT | IF_NEAREST);

    pixel = COLOR_BLACK.u32;
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_BLACK);
    GL_Upload32((byte *)&pixel, 1, 1, 0, IT_SPRITE, IF_REPEAT | IF_NEAREST, NULL);
    GL_SetFilterAndRepeat(IT_SPRITE, IF_REPEAT | IF_NEAREST);

    // init shell texture (don't set name to keep it immutable)
    R_SHELLTEXTURE->texnum = TEXNUM_WHITE;
}

static void GL_InitBeamTexture(void)
{
    byte pixels[16 * 16 * 4];
    byte *dst;
    float f;
    int i, j;

    dst = pixels;
    for (i = 0; i < 16; i++) {
        for (j = 0; j < 16; j++) {
            f = abs(j - 16 / 2) - 0.5f;
            f = 1.0f - f / (16 / 2 - 2.5f);
            dst[0] = 255;
            dst[1] = 255;
            dst[2] = 255;
            dst[3] = 255 * Q_clipf(f, 0, 1);
            dst += 4;
        }
    }

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_BEAM);
    GL_Upload32(pixels, 16, 16, 0, IT_SPRITE, IF_NONE, NULL);
    GL_SetFilterAndRepeat(IT_SPRITE, IF_NONE);
}

static void GL_InitRawTexture(void)
{
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_RAW);
    GL_SetFilterAndRepeat(IT_PIC, IF_NONE);
}

static void GL_InitCubemaps(void)
{
    gl_static.use_cubemaps = gl_static.use_shaders && gl_cubemaps->integer;
    if (!gl_static.use_cubemaps)
        return;

    // default cubemap for legacy skybox
    GL_ForceCubemap(TEXNUM_CUBEMAP_DEFAULT);
    GL_SetCubemapFilterAndRepeat();

    // intentionally incomplete cubemap that will always return black
    GL_ForceCubemap(TEXNUM_CUBEMAP_BLACK);
    GL_SetCubemapFilterAndRepeat();

    // init default sky texture
    image_t *sky = R_SKYTEXTURE;
    Q_strlcpy(sky->name, "SKYTEXTURE", sizeof(sky->name));
    sky->type = IT_SKY;
    sky->flags = IF_CUBEMAP;
    sky->texnum = TEXNUM_CUBEMAP_DEFAULT;
}

static void GL_InitPostProcTextureEx(int w, int h, GLenum min_filter, GLenum mag_filter)
{
    qglTexImage2D(GL_TEXTURE_2D, 0, gl_post_internal_format, w, h, 0,
                  gl_post_format, gl_post_type, NULL);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_filter);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag_filter);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static void GL_InitExposureTexture(int w, int h)
{
    GL_InitPostProcTextureEx(w, h, GL_NEAREST, GL_NEAREST);

    Q_assert((w == 0 && h == 0) || (w == 1 && h == 1));
    if (w == 1 && h == 1) {
        static const uint16_t half_identity[4] = {
            0x3c00, 0x3c00, 0x3c00, 0x3c00
        };
        static const GLfloat float_identity[4] = {
            1.0f, 1.0f, 1.0f, 1.0f
        };
        static const byte unorm_identity[4] = {255, 255, 255, 255};
        const void *identity;

        if (gl_post_type == GL_HALF_FLOAT)
            identity = half_identity;
        else if (gl_post_type == GL_FLOAT)
            identity = float_identity;
        else if (gl_post_type == GL_UNSIGNED_BYTE)
            identity = unorm_identity;
        else
            return;

        qglTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, gl_post_format,
                         gl_post_type, identity);
    }
}

static void GL_InitPostProcTexture(int w, int h)
{
    GL_InitPostProcTextureEx(w, h, GL_LINEAR, GL_LINEAR);
}

static void GL_InitFloatTexture(int w, int h, GLenum internal_format, GLenum format, GLenum type)
{
    qglTexImage2D(GL_TEXTURE_2D, 0, internal_format, w, h, 0, format, type, NULL);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

void GL_EnsureRefractionTexture(int w, int h)
{
    const bool want_mips = (w > 0 && h > 0) && R_Liquids_WantsRefractionMips() &&
                           (qglGenerateMipmap != NULL);
    if (w == refraction_width && h == refraction_height &&
        gl_static.refract_has_mips == want_mips)
        return;

    refraction_width = w;
    refraction_height = h;
    gl_static.refract_has_mips = want_mips;

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_REFRACT);
    GL_InitPostProcTexture(w, h);
    if (want_mips) {
        int max_mip = R_LIQUID_REFRACT_MIP_LEVELS - 1;
        int mw = w, mh = h, avail = 0;
        while ((mw > 1 || mh > 1) && avail < max_mip) {
            mw = max(mw >> 1, 1);
            mh = max(mh >> 1, 1);
            avail++;
        }
        if (gl_config.caps & QGL_CAP_TEXTURE_MAX_LEVEL) {
            qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
            qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, avail);
        }
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        qglGenerateMipmap(GL_TEXTURE_2D);
    } else if (w > 0 && h > 0 && (gl_config.caps & QGL_CAP_TEXTURE_MAX_LEVEL)) {
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    }
}

static int crt_fb_width;
static int crt_fb_height;
static bool crt_fb_ready;

static bool GL_CheckFramebufferStatus(bool check, const char *name, int w, int h,
                                      GLenum format, GLenum type, GLenum internal_format);

static int menu_blur_half_w;
static int menu_blur_half_h;
static int menu_blur_level_w;
static int menu_blur_level_h;
static bool menu_blur_fb_ready;

static bool GL_AllocMenuBlurTarget(GLuint fbo, GLuint tex, int w, int h, const char *name)
{
    GL_ForceTexture(TMU_TEXTURE, tex);
    qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0,
                  GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    qglBindFramebuffer(GL_FRAMEBUFFER, fbo);
    qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_TEXTURE_2D, tex, 0);
    return GL_CheckFramebufferStatus(true, name, w, h,
                                     GL_RGBA, GL_UNSIGNED_BYTE, GL_RGBA8);
}

bool GL_EnsureMenuBlurFramebuffers(int half_w, int half_h, int level_w, int level_h)
{
    if (!gl_static.use_shaders)
        return false;

    if (half_w <= 0 || half_h <= 0 || level_w <= 0 || level_h <= 0) {
        if (menu_blur_half_w || menu_blur_half_h ||
            menu_blur_level_w || menu_blur_level_h || menu_blur_fb_ready) {
            const GLuint texs[3] = {
                TEXNUM_PP_MENU_BLUR_HALF,
                TEXNUM_PP_MENU_BLUR_0,
                TEXNUM_PP_MENU_BLUR_1,
            };
            const GLuint fbos[3] = {
                FBO_MENU_BLUR_HALF,
                FBO_MENU_BLUR_0,
                FBO_MENU_BLUR_1,
            };
            for (int i = 0; i < 3; i++) {
                GL_ForceTexture(TMU_TEXTURE, texs[i]);
                qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 0, 0, 0,
                              GL_RGBA, GL_UNSIGNED_BYTE, NULL);
                qglBindFramebuffer(GL_FRAMEBUFFER, fbos[i]);
                qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                        GL_TEXTURE_2D, GL_NONE, 0);
            }
            qglBindFramebuffer(GL_FRAMEBUFFER, 0);
            menu_blur_half_w = 0;
            menu_blur_half_h = 0;
            menu_blur_level_w = 0;
            menu_blur_level_h = 0;
            menu_blur_fb_ready = false;
        }
        return false;
    }

    if (menu_blur_fb_ready &&
        menu_blur_half_w == half_w && menu_blur_half_h == half_h &&
        menu_blur_level_w == level_w && menu_blur_level_h == level_h) {
        return true;
    }

    GL_ClearErrors();
    bool ok = GL_AllocMenuBlurTarget(FBO_MENU_BLUR_HALF, TEXNUM_PP_MENU_BLUR_HALF,
                                     half_w, half_h, "FBO_MENU_BLUR_HALF") &&
              GL_AllocMenuBlurTarget(FBO_MENU_BLUR_0, TEXNUM_PP_MENU_BLUR_0,
                                     level_w, level_h, "FBO_MENU_BLUR_0") &&
              GL_AllocMenuBlurTarget(FBO_MENU_BLUR_1, TEXNUM_PP_MENU_BLUR_1,
                                     level_w, level_h, "FBO_MENU_BLUR_1");
    qglBindFramebuffer(GL_FRAMEBUFFER, 0);

    menu_blur_half_w = ok ? half_w : 0;
    menu_blur_half_h = ok ? half_h : 0;
    menu_blur_level_w = ok ? level_w : 0;
    menu_blur_level_h = ok ? level_h : 0;
    menu_blur_fb_ready = ok;
    return ok;
}

bool GL_EnsureCrtFramebuffer(int w, int h)
{
    if (!gl_static.use_shaders)
        return false;

    if (w <= 0 || h <= 0) {
        if (crt_fb_width || crt_fb_height || crt_fb_ready) {
            GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_CRT);
            qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 0, 0, 0,
                          GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            qglBindFramebuffer(GL_FRAMEBUFFER, FBO_CRT);
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                    GL_TEXTURE_2D, GL_NONE, 0);
            qglBindFramebuffer(GL_FRAMEBUFFER, 0);
            crt_fb_width = 0;
            crt_fb_height = 0;
            crt_fb_ready = false;
        }
        return false;
    }

    if (crt_fb_ready && crt_fb_width == w && crt_fb_height == h)
        return true;

    GL_ClearErrors();
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_CRT);
    qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0,
                  GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    qglBindFramebuffer(GL_FRAMEBUFFER, FBO_CRT);
    qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_TEXTURE_2D, TEXNUM_PP_CRT, 0);
    bool ok = GL_CheckFramebufferStatus(true, "FBO_CRT", w, h,
                                        GL_RGBA, GL_UNSIGNED_BYTE, GL_RGBA8);
    qglBindFramebuffer(GL_FRAMEBUFFER, 0);

    crt_fb_width = ok ? w : 0;
    crt_fb_height = ok ? h : 0;
    crt_fb_ready = ok;
    return ok;
}

static int crt_hist_fb_width;
static int crt_hist_fb_height;
static bool crt_hist_fb_ready;

bool GL_EnsureCrtHistoryFramebuffer(int w, int h, bool *out_fresh)
{
    if (out_fresh)
        *out_fresh = false;
    if (!gl_static.use_shaders)
        return false;

    if (w <= 0 || h <= 0) {
        if (crt_hist_fb_width || crt_hist_fb_height || crt_hist_fb_ready) {
            GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_CRT_HIST);
            qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 0, 0, 0,
                          GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            qglBindFramebuffer(GL_FRAMEBUFFER, FBO_CRT_HIST);
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                    GL_TEXTURE_2D, GL_NONE, 0);
            qglBindFramebuffer(GL_FRAMEBUFFER, 0);
            crt_hist_fb_width = 0;
            crt_hist_fb_height = 0;
            crt_hist_fb_ready = false;
        }
        return false;
    }

    if (crt_hist_fb_ready && crt_hist_fb_width == w && crt_hist_fb_height == h)
        return true;

    GL_ClearErrors();
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_CRT_HIST);
    qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0,
                  GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    qglBindFramebuffer(GL_FRAMEBUFFER, FBO_CRT_HIST);
    qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_TEXTURE_2D, TEXNUM_PP_CRT_HIST, 0);
    bool ok = GL_CheckFramebufferStatus(true, "FBO_CRT_HIST", w, h,
                                        GL_RGBA, GL_UNSIGNED_BYTE, GL_RGBA8);
    qglBindFramebuffer(GL_FRAMEBUFFER, 0);

    crt_hist_fb_width = ok ? w : 0;
    crt_hist_fb_height = ok ? h : 0;
    crt_hist_fb_ready = ok;
    if (ok && out_fresh)
        *out_fresh = true;
    return ok;
}

static void GL_InitDepthTexture(int w, int h, GLenum internal_format, GLenum format, GLenum type)
{
    if (w <= 0 || h <= 0) {
        gl_post_depth_internal_format = 0;
        gl_post_depth_format = 0;
        gl_post_depth_type = 0;
        internal_format = GL_DEPTH_COMPONENT16;
        format = GL_DEPTH_COMPONENT;
        type = GL_UNSIGNED_SHORT;
    } else {
        gl_post_depth_internal_format = internal_format;
        gl_post_depth_format = format;
        gl_post_depth_type = type;
    }

    qglTexImage2D(GL_TEXTURE_2D, 0, internal_format, w, h, 0, format, type, NULL);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static const char *GL_FramebufferStatusString(GLenum status)
{
    switch (status) {
        case GL_FRAMEBUFFER_COMPLETE:
            return "GL_FRAMEBUFFER_COMPLETE";
#ifdef GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT
        case GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT:
            return "GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT";
#endif
#ifdef GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT
        case GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT:
            return "GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT";
#endif
#ifdef GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER
        case GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER:
            return "GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER";
#endif
#ifdef GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER
        case GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER:
            return "GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER";
#endif
#ifdef GL_FRAMEBUFFER_UNSUPPORTED
        case GL_FRAMEBUFFER_UNSUPPORTED:
            return "GL_FRAMEBUFFER_UNSUPPORTED";
#endif
#ifdef GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE
        case GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE:
            return "GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE";
#endif
#ifdef GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS
        case GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS:
            return "GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS";
#endif
    }

    return "GL_FRAMEBUFFER_UNKNOWN";
}

static bool GL_CheckFramebufferStatus(bool check, const char *name, int w, int h,
                                      GLenum format, GLenum type, GLenum internal_format)
{
    if (GL_ShowErrors(__func__))
        return false;

    if (!check)
        return true;

    GLenum status = qglCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status == GL_FRAMEBUFFER_COMPLETE)
        return true;

    qglBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (gl_showerrors->integer) {
        if (format && type && internal_format) {
            if (gl_post_depth_format) {
                Com_EPrintf("%s framebuffer status %#x (%s) size %dx%d fmt %#x type %#x internal %#x depthfmt %#x depthtype %#x depthinternal %#x\n",
                            name, status, GL_FramebufferStatusString(status), w, h,
                            format, type, internal_format,
                            gl_post_depth_format, gl_post_depth_type, gl_post_depth_internal_format);
            } else {
                Com_EPrintf("%s framebuffer status %#x (%s) size %dx%d fmt %#x type %#x internal %#x\n",
                            name, status, GL_FramebufferStatusString(status), w, h,
                            format, type, internal_format);
            }
        } else {
            Com_EPrintf("%s framebuffer status %#x (%s) size %dx%d\n",
                        name, status, GL_FramebufferStatusString(status), w, h);
        }
    }

    return false;
}

#define CHECK_FB(check, name, w, h) \
    if (!GL_CheckFramebufferStatus(check, name, w, h, gl_post_format, gl_post_type, \
                                   gl_post_internal_format)) return false

typedef struct {
    GLenum internal_format;
    GLenum format;
    GLenum type;
    const char *name;
    bool uses_stencil;
} gl_depth_format_desc_t;

static bool GL_PostFxSupportsBloomMRT(void)
{
    GLint max_draw_buffers = 0;

    if (!qglDrawBuffers)
        return false;

    qglGetIntegerv(GL_MAX_DRAW_BUFFERS, &max_draw_buffers);
    return max_draw_buffers >= 2;
}

static bool GL_InitBloomTargets(bool bloom_effect, int render_w, int render_h,
                                GLenum fallback_internal, GLenum fallback_format,
                                GLenum fallback_type)
{
    if (!bloom_effect || render_w <= 0 || render_h <= 0) {
        memset(&gl_static.bloom_chain, 0, sizeof(gl_static.bloom_chain));
        gl_static.bloom_scratch_allocated = false;
        gl_bloom_alloc_format = 0;
        for (uint32_t i = 0; i < R_BLOOM_MAX_LEVELS; i++) {
            GL_ForceTexture(TMU_TEXTURE, GL_BloomMipTex(i));
            GL_InitPostProcTexture(0, 0);
            qglBindFramebuffer(GL_FRAMEBUFFER, GL_BloomMipFbo(i));
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                    GL_TEXTURE_2D, GL_NONE, 0);
        }
        GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_BLUR_1);
        GL_InitPostProcTexture(0, 0);
        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_BLUR_1);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                GL_TEXTURE_2D, GL_NONE, 0);
        return true;
    }

    int downscale = gl_bloom_downscale
        ? R_Bloom_ClampDownscale(gl_bloom_downscale->integer)
        : R_BLOOM_DEFAULT_DOWNSCALE;
    int levels = gl_bloom_levels
        ? R_Bloom_ClampLevels(gl_bloom_levels->integer)
        : R_BLOOM_DEFAULT_LEVELS;
    int iterations = gl_bloom_iterations
        ? R_Bloom_ClampIterations(gl_bloom_iterations->integer)
        : 1;

    r_bloom_mip_chain_t chain;
    R_Bloom_CalcMipChain((uint32_t)render_w, (uint32_t)render_h,
                         downscale, levels, &chain);
    const bool need_scratch = (chain.level_count <= 1u) || (iterations > 1);

    if (gl_bloom_alloc_format != 0 &&
        gl_static.bloom_scratch_allocated == need_scratch &&
        gl_static.bloom_chain.level_count == chain.level_count &&
        memcmp(gl_static.bloom_chain.width, chain.width, sizeof(chain.width)) == 0 &&
        memcmp(gl_static.bloom_chain.height, chain.height, sizeof(chain.height)) == 0) {
        return true;
    }

    memset(&gl_static.bloom_chain, 0, sizeof(gl_static.bloom_chain));
    gl_static.bloom_scratch_allocated = false;
    gl_bloom_alloc_format = 0;

    /* Probe floating-point bloom pyramid format:
     * 1) RGBA16F (64 bpp half-float RGBA — guaranteed color-renderable in GL 3+,
     *    uniform 10-bit RGB mantissa precision, and matches the 4-channel RGBA
     *    layout of FBO_SCENE without triggering Intel OpenGL MRT fragment
     *    shader recompiles on transitions from alpha-less R11G11B10F targets)
     * 2) R11G11B10F (32 bpp unsigned float fallback)
     * 3) Scene post-process format fallback (e.g. RGBA8 on restricted GL/GLES). */
    const struct {
        GLenum internal_format;
        GLenum format;
        GLenum type;
    } candidates[] = {
        { GL_RGBA16F,        GL_RGBA, GL_HALF_FLOAT },
        { GL_R11F_G11F_B10F, GL_RGB,  GL_UNSIGNED_INT_10F_11F_11F_REV },
        { fallback_internal, fallback_format, fallback_type },
    };

    GLenum chosen_internal = 0;
    GLenum chosen_format = 0;
    GLenum chosen_type = 0;

    for (size_t c = 0; c < q_countof(candidates); c++) {
        GL_ClearErrors();
        GL_ForceTexture(TMU_TEXTURE, GL_BloomMipTex(0));
        GL_InitFloatTexture((int)chain.width[0], (int)chain.height[0],
                            candidates[c].internal_format,
                            candidates[c].format,
                            candidates[c].type);
        qglBindFramebuffer(GL_FRAMEBUFFER, GL_BloomMipFbo(0));
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                GL_TEXTURE_2D, GL_BloomMipTex(0), 0);
        if (qglGetError() == GL_NO_ERROR &&
            qglCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
            chosen_internal = candidates[c].internal_format;
            chosen_format = candidates[c].format;
            chosen_type = candidates[c].type;
            break;
        }
    }

    if (!chosen_internal) {
        GL_ClearErrors();
        return GL_CheckFramebufferStatus(true, "FBO_BLUR_0",
                                         (int)chain.width[0], (int)chain.height[0],
                                         fallback_format, fallback_type,
                                         fallback_internal);
    }

    for (uint32_t i = 1; i < R_BLOOM_MAX_LEVELS; i++) {
        GL_ForceTexture(TMU_TEXTURE, GL_BloomMipTex(i));
        qglBindFramebuffer(GL_FRAMEBUFFER, GL_BloomMipFbo(i));
        if (i < chain.level_count) {
            GL_InitFloatTexture((int)chain.width[i], (int)chain.height[i],
                                chosen_internal, chosen_format, chosen_type);
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                    GL_TEXTURE_2D, GL_BloomMipTex(i), 0);
            if (!GL_CheckFramebufferStatus(true, va("FBO_BLOOM_MIP%u", i),
                                           (int)chain.width[i], (int)chain.height[i],
                                           chosen_format, chosen_type,
                                           chosen_internal)) {
                return false;
            }
        } else {
            GL_InitPostProcTexture(0, 0);
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                    GL_TEXTURE_2D, GL_NONE, 0);
        }
    }

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_BLUR_1);
    qglBindFramebuffer(GL_FRAMEBUFFER, FBO_BLUR_1);
    if (need_scratch) {
        GL_InitFloatTexture((int)chain.width[0], (int)chain.height[0],
                            chosen_internal, chosen_format, chosen_type);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                GL_TEXTURE_2D, TEXNUM_PP_BLUR_1, 0);
        if (!GL_CheckFramebufferStatus(true, "FBO_BLUR_1",
                                       (int)chain.width[0], (int)chain.height[0],
                                       chosen_format, chosen_type,
                                       chosen_internal)) {
            return false;
        }
    } else {
        GL_InitPostProcTexture(0, 0);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                GL_TEXTURE_2D, GL_NONE, 0);
    }

    gl_static.bloom_chain = chain;
    gl_static.bloom_scratch_allocated = need_scratch;
    gl_bloom_alloc_format = chosen_internal;
    return true;
}

static void GL_DeleteMsaaRenderbuffers(void)
{
    if (gl_static.msaa_color_rbo) {
        qglDeleteRenderbuffers(1, &gl_static.msaa_color_rbo);
        gl_static.msaa_color_rbo = 0;
    }
    if (gl_static.msaa_bloom_rbo) {
        qglDeleteRenderbuffers(1, &gl_static.msaa_bloom_rbo);
        gl_static.msaa_bloom_rbo = 0;
    }
    if (gl_static.msaa_depth_rbo) {
        qglDeleteRenderbuffers(1, &gl_static.msaa_depth_rbo);
        gl_static.msaa_depth_rbo = 0;
    }
    if (gl_static.msaa_stencil_rbo) {
        qglDeleteRenderbuffers(1, &gl_static.msaa_stencil_rbo);
        gl_static.msaa_stencil_rbo = 0;
    }
    gl_static.postfx_msaa_samples = 0;
    gl_static.postfx_msaa_depth_stencil = false;
}

static void GL_EnsureMsaaRenderbuffers(void)
{
    if (!gl_static.msaa_color_rbo)
        qglGenRenderbuffers(1, &gl_static.msaa_color_rbo);
    if (!gl_static.msaa_bloom_rbo)
        qglGenRenderbuffers(1, &gl_static.msaa_bloom_rbo);
    if (!gl_static.msaa_depth_rbo)
        qglGenRenderbuffers(1, &gl_static.msaa_depth_rbo);
    if (!gl_static.msaa_stencil_rbo)
        qglGenRenderbuffers(1, &gl_static.msaa_stencil_rbo);
}

void GL_ResolveSceneFramebuffer(bool resolve_color, bool resolve_bloom,
                                bool resolve_depth)
{
    if (gl_static.postfx_msaa_samples <= 0 || !qglBlitFramebuffer ||
        glr.framebuffer_width <= 0 || glr.framebuffer_height <= 0)
        return;

    const int w = glr.framebuffer_width;
    const int h = glr.framebuffer_height;
    const bool scissor_was_enabled = draw.scissor;
    if (scissor_was_enabled)
        qglDisable(GL_SCISSOR_TEST);

    qglBindFramebuffer(GL_READ_FRAMEBUFFER, FBO_SCENE);
    qglBindFramebuffer(GL_DRAW_FRAMEBUFFER, FBO_SCENE_RESOLVE);

    if (resolve_color) {
        static const GLenum att0[1] = { GL_COLOR_ATTACHMENT0 };
        if (qglReadBuffer)
            qglReadBuffer(GL_COLOR_ATTACHMENT0);
        if (qglDrawBuffers)
            qglDrawBuffers(1, att0);
        qglBlitFramebuffer(0, 0, w, h, 0, 0, w, h,
                           GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }

    if (resolve_bloom && gl_static.postfx_bloom_mrt) {
        static const GLenum att1[1] = { GL_COLOR_ATTACHMENT1 };
        if (qglReadBuffer)
            qglReadBuffer(GL_COLOR_ATTACHMENT1);
        if (qglDrawBuffers)
            qglDrawBuffers(1, att1);
        qglBlitFramebuffer(0, 0, w, h, 0, 0, w, h,
                           GL_COLOR_BUFFER_BIT, GL_NEAREST);
        if (qglReadBuffer)
            qglReadBuffer(GL_COLOR_ATTACHMENT0);
    }

    if (resolve_depth && gl_static.postfx_dof) {
        qglBlitFramebuffer(0, 0, w, h, 0, 0, w, h,
                           GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    }

    if (scissor_was_enabled)
        qglEnable(GL_SCISSOR_TEST);

    qglBindFramebuffer(GL_FRAMEBUFFER, glr.framebuffer_bound ? FBO_SCENE : 0);
}

static bool GL_InitFramebuffersWithFormat(bool dof_active, bool crt_active, bool refract_active,
                                          bool postfx_active, bool bloom_mrt,
                                          int msaa_samples,
                                          GLenum internal_format, GLenum format, GLenum type,
                                          GLenum depth_internal_format, GLenum depth_format,
                                          GLenum depth_type)
{
    int scene_w = 0, scene_h = 0, bloom_w = 0, bloom_h = 0;
    int dof_coc_w = 0, dof_coc_h = 0;
    int dof_down_w = 0, dof_down_h = 0;
    int crt_w = 0, crt_h = 0;
    int post_w = 0, post_h = 0;
    int exposure_w = 0, exposure_h = 0;
    int render_w = glr.render_width ? glr.render_width : glr.fd.width;
    int render_h = glr.render_height ? glr.render_height : glr.fd.height;
    bool bloom_effect = gl_bloom->integer != 0;

    gl_post_internal_format = internal_format;
    gl_post_format = format;
    gl_post_type = type;

    if (gl_waterwarp->integer || bloom_effect || dof_active || crt_active || refract_active ||
        postfx_active || render_w != glr.fd.width || render_h != glr.fd.height) {
        scene_w = render_w;
        scene_h = render_h;
    }

    if (bloom_effect && bloom_mrt) {
        bloom_w = render_w;
        bloom_h = render_h;
    }

    if (dof_active && scene_w && scene_h) {
        uint32_t down_w = 1, down_h = 1;
        R_CalcDofDownsampleExtent((uint32_t)scene_w, (uint32_t)scene_h,
                                  NULL, &down_w, &down_h);
        dof_coc_w = scene_w;
        dof_coc_h = scene_h;
        dof_down_w = (int)down_w;
        dof_down_h = (int)down_h;
        post_w = scene_w;
        post_h = scene_h;
    }

    // Allocate 1x1 exposure ping-pong textures only when HDR auto-exposure is
    // actually active so ordinary LDR/static-HDR frames pay zero extra FBO cost.
    if (postfx_active && gl_hdr && gl_hdr->integer &&
        gl_hdr_auto && gl_hdr_auto->integer) {
        exposure_w = 1;
        exposure_h = 1;
    }

    if (crt_active) {
        crt_w = r_config.width;
        crt_h = r_config.height;
    }

    GL_ClearErrors();

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_SCENE);
    GL_InitPostProcTexture(scene_w, scene_h);

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_BLOOM);
    GL_InitPostProcTexture(bloom_w, bloom_h);

    const bool exposure_changed = (exposure_w != gl_exposure_alloc_w) ||
        (exposure_w > 0 && gl_exposure_alloc_format != internal_format);
    if (exposure_changed) {
        GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_EXPOSURE_0);
        GL_InitExposureTexture(exposure_w, exposure_h);

        GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_EXPOSURE_1);
        GL_InitExposureTexture(exposure_w, exposure_h);

        GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_LUMA);
        GL_InitFloatTexture(exposure_w ? 16 : 0, exposure_h ? 16 : 0,
                            gl_post_internal_format, gl_post_format, gl_post_type);
    }

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_POST);
    GL_InitPostProcTexture(post_w, post_h);

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_DEPTH);
    if (dof_active && scene_w && scene_h)
        GL_InitDepthTexture(scene_w, scene_h, depth_internal_format, depth_format, depth_type);
    else
        GL_InitDepthTexture(0, 0, depth_internal_format, depth_format, depth_type);

    if (crt_active) {
        GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_CRT);
        GL_InitPostProcTexture(crt_w, crt_h);
    }

    // Allocate the refraction copy lazily only when transparent warp faces and
    // refraction are both active; GL_UpdateRefractionTexture still ensures it
    // on demand if enabled mid-frame.
    GL_EnsureRefractionTexture(refract_active ? scene_w : 0,
                               refract_active ? scene_h : 0);

    const bool use_msaa = msaa_samples >= 2 && scene_w > 0 && scene_h > 0 &&
                          qglRenderbufferStorageMultisample && qglBlitFramebuffer;

    if (use_msaa) {
        // Configure single-sample resolve target FBO_SCENE_RESOLVE backed by
        // TEXNUM_PP_SCENE, optional TEXNUM_PP_BLOOM, and optional TEXNUM_PP_DEPTH.
        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_SCENE_RESOLVE);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, TEXNUM_PP_SCENE, 0);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, bloom_w ? TEXNUM_PP_BLOOM : GL_NONE, 0);
        qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, GL_NONE);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, GL_NONE, 0);
        qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, GL_NONE);
        if (dof_active) {
            if (depth_format == GL_DEPTH_STENCIL) {
                qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D,
                                        TEXNUM_PP_DEPTH, 0);
            } else {
                qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                                        TEXNUM_PP_DEPTH, 0);
            }
        }
        if (bloom_mrt) {
            static const GLenum buffers[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
            qglDrawBuffers(2, buffers);
        } else {
            static const GLenum buffers[1] = { GL_COLOR_ATTACHMENT0 };
            qglDrawBuffers(1, buffers);
        }
        CHECK_FB(scene_w, "FBO_SCENE_RESOLVE", scene_w, scene_h);

        // Configure multisampled FBO_SCENE backed by multisampled renderbuffers.
        GL_EnsureMsaaRenderbuffers();

        qglBindRenderbuffer(GL_RENDERBUFFER, gl_static.msaa_color_rbo);
        qglRenderbufferStorageMultisample(GL_RENDERBUFFER, msaa_samples, internal_format, scene_w, scene_h);

        if (bloom_w) {
            qglBindRenderbuffer(GL_RENDERBUFFER, gl_static.msaa_bloom_rbo);
            qglRenderbufferStorageMultisample(GL_RENDERBUFFER, msaa_samples, internal_format, bloom_w, bloom_h);
        }

        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_SCENE);
        qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, gl_static.msaa_color_rbo);
        qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_RENDERBUFFER,
                                   bloom_w ? gl_static.msaa_bloom_rbo : GL_NONE);
        qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, GL_NONE);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, GL_NONE, 0);
        qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, GL_NONE);

        if (dof_active) {
            const bool allow_stencil = r_dof_allow_stencil && r_dof_allow_stencil->integer;
            qglBindRenderbuffer(GL_RENDERBUFFER, gl_static.msaa_depth_rbo);
            qglRenderbufferStorageMultisample(GL_RENDERBUFFER, msaa_samples, depth_internal_format, scene_w, scene_h);
            if (depth_format == GL_DEPTH_STENCIL) {
                qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                                           gl_static.msaa_depth_rbo);
                gl_static.postfx_msaa_depth_stencil = true;
            } else {
                qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                                           gl_static.msaa_depth_rbo);
                gl_static.postfx_msaa_depth_stencil = false;
                if (allow_stencil && gl_config.stencilbits) {
                    qglBindRenderbuffer(GL_RENDERBUFFER, gl_static.msaa_stencil_rbo);
                    qglRenderbufferStorageMultisample(GL_RENDERBUFFER, msaa_samples, GL_STENCIL_INDEX8, scene_w, scene_h);
                    qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                                               gl_static.msaa_stencil_rbo);
                }
            }
        } else {
            qglBindRenderbuffer(GL_RENDERBUFFER, gl_static.msaa_depth_rbo);
            qglRenderbufferStorageMultisample(GL_RENDERBUFFER, msaa_samples, GL_DEPTH24_STENCIL8, scene_w, scene_h);
            qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                                       gl_static.msaa_depth_rbo);
            gl_static.postfx_msaa_depth_stencil = true;
        }
        qglBindRenderbuffer(GL_RENDERBUFFER, 0);

        if (bloom_mrt) {
            static const GLenum buffers[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
            qglDrawBuffers(2, buffers);
        } else {
            static const GLenum buffers[1] = { GL_COLOR_ATTACHMENT0 };
            qglDrawBuffers(1, buffers);
        }

        CHECK_FB(scene_w, "FBO_SCENE(MSAA)", scene_w, scene_h);
        gl_static.postfx_msaa_samples = msaa_samples;
    } else {
        // Single-sample zero-overhead path: detach resolve FBO and free MSAA RBOs.
        if (gl_static.postfx_msaa_samples > 0 || gl_static.msaa_color_rbo) {
            qglBindFramebuffer(GL_FRAMEBUFFER, FBO_SCENE_RESOLVE);
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, GL_NONE, 0);
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, GL_NONE, 0);
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, GL_NONE, 0);
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, GL_NONE, 0);
            GL_DeleteMsaaRenderbuffers();
        }

        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_SCENE);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, scene_w ? TEXNUM_PP_SCENE : GL_NONE, 0);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, bloom_w ? TEXNUM_PP_BLOOM : GL_NONE, 0);

        if (dof_active) {
            const bool allow_stencil = r_dof_allow_stencil && r_dof_allow_stencil->integer;

            qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, GL_NONE);
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, GL_NONE, 0);
            qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, GL_NONE);
            if (depth_format == GL_DEPTH_STENCIL) {
                qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D,
                                        scene_w ? TEXNUM_PP_DEPTH : GL_NONE, 0);
            } else {
                qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                                        scene_w ? TEXNUM_PP_DEPTH : GL_NONE, 0);

                if (allow_stencil && gl_config.stencilbits) {
                    qglBindRenderbuffer(GL_RENDERBUFFER, gl_static.renderbuffer);
                    qglRenderbufferStorage(GL_RENDERBUFFER, GL_STENCIL_INDEX8, scene_w, scene_h);
                    qglBindRenderbuffer(GL_RENDERBUFFER, 0);
                    qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                                               scene_w ? gl_static.renderbuffer : GL_NONE);
                } else {
                    qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, GL_NONE);
                }
            }
        } else {
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, GL_NONE, 0);
            qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, GL_NONE);
            qglBindRenderbuffer(GL_RENDERBUFFER, gl_static.renderbuffer);
            qglRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, scene_w, scene_h);
            qglBindRenderbuffer(GL_RENDERBUFFER, 0);

            qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, scene_w ? gl_static.renderbuffer : GL_NONE);
        }

        if (scene_w) {
            if (bloom_mrt) {
                static const GLenum buffers[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
                qglDrawBuffers(2, buffers);
            } else {
                static const GLenum buffers[1] = { GL_COLOR_ATTACHMENT0 };
                qglDrawBuffers(1, buffers);
            }
        }

        CHECK_FB(scene_w, "FBO_SCENE", scene_w, scene_h);
    }

    if (!GL_InitBloomTargets(bloom_effect, render_w, render_h,
                             internal_format, format, type)) {
        return false;
    }

    if (crt_active) {
        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_CRT);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, crt_w ? TEXNUM_PP_CRT : GL_NONE, 0);

        CHECK_FB(crt_w, "FBO_CRT", crt_w, crt_h);
    }

    qglBindFramebuffer(GL_FRAMEBUFFER, FBO_POST);
    qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, post_w ? TEXNUM_PP_POST : GL_NONE, 0);

    CHECK_FB(post_w, "FBO_POST", post_w, post_h);

    if (exposure_changed) {
        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_EXPOSURE_0);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                exposure_w ? TEXNUM_PP_EXPOSURE_0 : GL_NONE, 0);

        CHECK_FB(exposure_w, "FBO_EXPOSURE_0", exposure_w, exposure_h);

        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_EXPOSURE_1);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                exposure_w ? TEXNUM_PP_EXPOSURE_1 : GL_NONE, 0);

        CHECK_FB(exposure_w, "FBO_EXPOSURE_1", exposure_w, exposure_h);

        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_LUMA);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                exposure_w ? TEXNUM_PP_LUMA : GL_NONE, 0);

        CHECK_FB(exposure_w, "FBO_LUMA", exposure_w ? 16 : 0, exposure_h ? 16 : 0);

        gl_exposure_alloc_w = exposure_w;
        gl_exposure_alloc_format = exposure_w ? internal_format : 0;
    }

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_DOF_COC);
    if (dof_coc_w) {
        GL_InitFloatTexture(dof_coc_w, dof_coc_h, GL_R16F, GL_RED, GL_HALF_FLOAT);
        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_DOF_COC);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                TEXNUM_PP_DOF_COC, 0);
        bool r16f_ok = (qglGetError() == GL_NO_ERROR) &&
                       (qglCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
        if (!r16f_ok) {
            GL_ClearErrors();
            GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_DOF_COC);
            GL_InitFloatTexture(dof_coc_w, dof_coc_h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT);
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                    TEXNUM_PP_DOF_COC, 0);
            if (!GL_CheckFramebufferStatus(true, "FBO_DOF_COC", dof_coc_w, dof_coc_h,
                                           GL_RGBA, GL_HALF_FLOAT, GL_RGBA16F))
                return false;
        }
    } else {
        GL_InitFloatTexture(0, 0, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT);
        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_DOF_COC);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, GL_NONE, 0);
    }

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_DOF_0);
    GL_InitFloatTexture(dof_down_w, dof_down_h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT);
    qglBindFramebuffer(GL_FRAMEBUFFER, FBO_DOF_0);
    qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                            dof_down_w ? TEXNUM_PP_DOF_0 : GL_NONE, 0);
    if (!GL_CheckFramebufferStatus(dof_down_w, "FBO_DOF_0", dof_down_w, dof_down_h,
                                   GL_RGBA, GL_HALF_FLOAT, GL_RGBA16F))
        return false;

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_DOF_1);
    GL_InitFloatTexture(dof_down_w, dof_down_h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT);
    qglBindFramebuffer(GL_FRAMEBUFFER, FBO_DOF_1);
    qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                            dof_down_w ? TEXNUM_PP_DOF_1 : GL_NONE, 0);
    if (!GL_CheckFramebufferStatus(dof_down_w, "FBO_DOF_1", dof_down_w, dof_down_h,
                                   GL_RGBA, GL_HALF_FLOAT, GL_RGBA16F))
        return false;

    qglBindFramebuffer(GL_FRAMEBUFFER, 0);

    gl_static.scene_depth_internal_format = depth_internal_format;
    gl_static.scene_depth_format = depth_format;
    gl_static.scene_depth_type = depth_type;
    gl_static.depth_copy_frame = 0;

    return true;
}

static bool GL_InitFramebuffersForColorFormat(bool dof_active, bool crt_active,
                                              bool refract_active,
                                              bool postfx_active, bool bloom_mrt,
                                              int msaa_samples,
                                              GLenum internal_format,
                                              GLenum format, GLenum type)
{
    static const gl_depth_format_desc_t depth_formats[] = {
#if defined(GL_DEPTH24_STENCIL8) && defined(GL_UNSIGNED_INT_24_8)
        { GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, "D24S8", true },
#endif
#if defined(GL_DEPTH32F_STENCIL8) && defined(GL_FLOAT_32_UNSIGNED_INT_24_8_REV)
        { GL_DEPTH32F_STENCIL8, GL_DEPTH_STENCIL,
          GL_FLOAT_32_UNSIGNED_INT_24_8_REV, "D32FS8", true },
#endif
        { GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, "D24", false },
        { GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, "D16", false },
#ifdef GL_DEPTH_COMPONENT32F
        { GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, "D32F", false },
#endif
    };
    const bool allow_stencil = !r_dof_allow_stencil || r_dof_allow_stencil->integer;
    const char *preferred_depth = NULL;

    if (!dof_active) {
        return GL_InitFramebuffersWithFormat(
            false, crt_active, refract_active, postfx_active, bloom_mrt,
            msaa_samples, internal_format, format, type, GL_DEPTH_COMPONENT24,
            GL_DEPTH_COMPONENT, GL_UNSIGNED_INT);
    }

    for (size_t i = 0; i < q_countof(depth_formats); i++) {
        const gl_depth_format_desc_t *depth = &depth_formats[i];
        if (depth->uses_stencil && !allow_stencil)
            continue;
        if (!preferred_depth)
            preferred_depth = depth->name;

        if (GL_InitFramebuffersWithFormat(
                true, crt_active, refract_active, postfx_active, bloom_mrt,
                msaa_samples, internal_format, format, type,
                depth->internal_format, depth->format, depth->type)) {
            if (preferred_depth && strcmp(preferred_depth, depth->name)) {
                Com_WPrintf("PostFX: depth format %s unsupported, using %s.\n",
                            preferred_depth, depth->name);
            }
            return true;
        }
    }

    return false;
}

static bool GL_InitFramebuffersVariant(bool dof_active, bool crt_active,
                                       bool refract_active, bool postfx_active,
                                       bool bloom_mrt, int msaa_samples,
                                       bool hdr_requested)
{
    if (!hdr_requested)
        gl_hdr_warned = false;

    if (hdr_requested) {
        if (GL_InitFramebuffersForColorFormat(
                dof_active, crt_active, refract_active, postfx_active,
                bloom_mrt, msaa_samples, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT)) {
            gl_static.hdr_active = true;
            gl_hdr_warned = false;
            return true;
        }
        if (GL_InitFramebuffersForColorFormat(
                dof_active, crt_active, refract_active, postfx_active,
                bloom_mrt, msaa_samples, GL_R11F_G11F_B10F, GL_RGB, GL_HALF_FLOAT)) {
            gl_static.hdr_active = true;
            gl_hdr_warned = false;
            return true;
        }

        if (!gl_hdr_warned) {
            Com_WPrintf("HDR framebuffer unsupported, falling back to LDR.\n");
            gl_hdr_warned = true;
        }
    }

    gl_static.hdr_active = false;
    return GL_InitFramebuffersForColorFormat(
        dof_active, crt_active, refract_active, postfx_active, bloom_mrt,
        msaa_samples, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE);
}

static bool GL_InitFramebuffersForSamples(bool dof_active, bool crt_active,
                                          bool refract_active, bool postfx_active,
                                          bool bloom_mrt, int msaa_samples,
                                          bool hdr_requested)
{
    if (GL_InitFramebuffersVariant(dof_active, crt_active, refract_active,
                                   postfx_active, bloom_mrt, msaa_samples,
                                   hdr_requested)) {
        gl_static.postfx_bloom_mrt = bloom_mrt;
        gl_static.postfx_dof = dof_active;
        if (dof_active)
            gl_dof_warned = false;
        return true;
    }

    if (bloom_mrt &&
        GL_InitFramebuffersVariant(dof_active, crt_active, refract_active,
                                   postfx_active, false, msaa_samples,
                                   hdr_requested)) {
        if (!gl_bloom_mrt_warned) {
            Com_WPrintf("PostFX: bloom MRT unsupported, using scene-only bloom.\n");
            gl_bloom_mrt_warned = true;
        }
        gl_static.postfx_bloom_mrt = false;
        gl_static.postfx_dof = dof_active;
        if (dof_active)
            gl_dof_warned = false;
        return true;
    }

    if (dof_active &&
        GL_InitFramebuffersVariant(false, crt_active, refract_active,
                                   postfx_active, bloom_mrt, msaa_samples,
                                   hdr_requested)) {
        if (!gl_dof_warned) {
            Com_WPrintf("PostFX: DOF depth unsupported, disabling DOF.\n");
            gl_dof_warned = true;
        }
        gl_static.postfx_bloom_mrt = bloom_mrt;
        gl_static.postfx_dof = false;
        return true;
    }

    if (bloom_mrt && dof_active &&
        GL_InitFramebuffersVariant(false, crt_active, refract_active,
                                   postfx_active, false, msaa_samples,
                                   hdr_requested)) {
        if (!gl_bloom_mrt_warned) {
            Com_WPrintf("PostFX: bloom MRT unsupported, using scene-only bloom.\n");
            gl_bloom_mrt_warned = true;
        }
        if (!gl_dof_warned) {
            Com_WPrintf("PostFX: DOF depth unsupported, disabling DOF.\n");
            gl_dof_warned = true;
        }
        gl_static.postfx_bloom_mrt = false;
        gl_static.postfx_dof = false;
        return true;
    }

    return false;
}

bool GL_InitFramebuffers(bool dof_active, bool crt_active, bool refract_active,
                         bool postfx_active, bool hdr_requested)
{
    bool bloom_mrt = gl_bloom->integer && GL_PostFxSupportsBloomMRT();

    if (!gl_bloom->integer || bloom_mrt)
        gl_bloom_mrt_warned = false;
    else if (!gl_bloom_mrt_warned) {
        Com_WPrintf("PostFX: bloom MRT unsupported, using scene-only bloom.\n");
        gl_bloom_mrt_warned = true;
    }

    if (!dof_active)
        gl_dof_warned = false;

    const int requested_msaa = GL_GetRequestedMsaaSamples();
    int msaa_samples = (qglRenderbufferStorageMultisample && qglBlitFramebuffer)
        ? R_Msaa_SanitizeSamples(requested_msaa, gl_config.max_samples) : 0;

    if (requested_msaa < 2)
        gl_msaa_warned = false;

    for (int try_samples = msaa_samples; ; try_samples = (try_samples > 2) ? (try_samples >> 1) : 0) {
        if (GL_InitFramebuffersForSamples(dof_active, crt_active, refract_active,
                                          postfx_active, bloom_mrt, try_samples,
                                          hdr_requested)) {
            if (requested_msaa >= 2 && try_samples < requested_msaa && !gl_msaa_warned) {
                Com_WPrintf("PostFX: requested %dx MSAA unsupported, using %dx.\n",
                            requested_msaa, try_samples);
                gl_msaa_warned = true;
            } else if (try_samples >= requested_msaa) {
                gl_msaa_warned = false;
            }
            return true;
        }
        if (try_samples == 0)
            break;
    }

    gl_static.hdr_active = false;
    gl_static.postfx_bloom_mrt = false;
    gl_static.postfx_dof = false;
    gl_static.postfx_msaa_samples = 0;
    return false;
}

bool GL_CopySceneDepthForFX(void)
{
    if (!gl_static.use_shaders || !glr.framebuffer_bound || !gl_static.postfx_dof ||
        glr.in_reflection_pass ||
        glr.framebuffer_width <= 0 || glr.framebuffer_height <= 0 || !qglBlitFramebuffer)
        return false;

    const int w = glr.framebuffer_width;
    const int h = glr.framebuffer_height;
    const bool is_msaa = gl_static.postfx_msaa_samples > 0;

    if (gl_static.depth_copy_frame == glr.drawframe &&
        gl_static.depth_copy_msaa == is_msaa &&
        (is_msaa || (gl_static.depth_copy_allocated &&
                     gl_static.depth_copy_width == w &&
                     gl_static.depth_copy_height == h))) {
        return true;
    }

    if (is_msaa) {
        /* MSAA FBO_SCENE uses msaa_depth_rbo; resolving into FBO_SCENE_RESOLVE writes
         * TEXNUM_PP_DEPTH with zero feedback loop. */
        GL_ResolveSceneFramebuffer(false, false, true);
        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_SCENE);
        gl_static.depth_copy_frame = glr.drawframe;
        gl_static.depth_copy_msaa = true;
        return true;
    }

    if (!FBO_DEPTH_COPY || !TEXNUM_PP_DEPTH_COPY)
        return false;

    const GLenum want_ifmt = gl_static.scene_depth_internal_format
                                 ? gl_static.scene_depth_internal_format
                                 : GL_DEPTH24_STENCIL8;
    const GLenum want_fmt = gl_static.scene_depth_format
                                ? gl_static.scene_depth_format
                                : GL_DEPTH_STENCIL;
    const GLenum want_type = gl_static.scene_depth_type
                                 ? gl_static.scene_depth_type
                                 : GL_UNSIGNED_INT_24_8;

    if (!gl_static.depth_copy_allocated ||
        gl_static.depth_copy_width != w || gl_static.depth_copy_height != h ||
        gl_static.depth_copy_format != want_ifmt) {
        const GLenum attach = (want_fmt == GL_DEPTH_STENCIL)
                                  ? GL_DEPTH_STENCIL_ATTACHMENT
                                  : GL_DEPTH_ATTACHMENT;
        GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_DEPTH_COPY);
        qglTexImage2D(GL_TEXTURE_2D, 0, (GLint)want_ifmt, w, h, 0,
                      want_fmt, want_type, NULL);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        qglBindFramebuffer(GL_FRAMEBUFFER, FBO_DEPTH_COPY);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                                GL_TEXTURE_2D, GL_NONE, 0);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                GL_TEXTURE_2D, GL_NONE, 0);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, attach,
                                GL_TEXTURE_2D, TEXNUM_PP_DEPTH_COPY, 0);
        if (qglCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            /* Fallback to pure 24-bit depth texture */
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                                    GL_TEXTURE_2D, GL_NONE, 0);
            GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_DEPTH_COPY);
            qglTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0,
                          GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
            qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                    GL_TEXTURE_2D, TEXNUM_PP_DEPTH_COPY, 0);
            if (qglCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                qglBindFramebuffer(GL_FRAMEBUFFER, FBO_SCENE);
                gl_static.depth_copy_allocated = false;
                gl_static.depth_copy_format = 0;
                return false;
            }
        }
        gl_static.depth_copy_allocated = true;
        gl_static.depth_copy_width = w;
        gl_static.depth_copy_height = h;
        gl_static.depth_copy_format = want_ifmt;
    }

    qglBindFramebuffer(GL_READ_FRAMEBUFFER, FBO_SCENE);
    qglBindFramebuffer(GL_DRAW_FRAMEBUFFER, FBO_DEPTH_COPY);
    qglBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    qglBindFramebuffer(GL_FRAMEBUFFER, FBO_SCENE);
    gl_static.depth_copy_frame = glr.drawframe;
    gl_static.depth_copy_msaa = false;
    return true;
}

bool GL_EnsureReflectTarget(int w, int h)
{
    if (!gl_static.use_shaders || !FBO_REFLECT || !TEXNUM_PP_REFLECT || w <= 0 || h <= 0)
        return false;
    const bool want_hdr = gl_static.hdr_active;
    if (gl_static.reflect_width == w && gl_static.reflect_height == h &&
        gl_static.reflect_hdr == want_hdr && gl_static.reflect_depth_rbo) {
        return true;
    }

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_REFLECT);
    if (want_hdr) {
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
    } else {
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    if (!gl_static.reflect_depth_rbo)
        qglGenRenderbuffers(1, &gl_static.reflect_depth_rbo);
    qglBindRenderbuffer(GL_RENDERBUFFER, gl_static.reflect_depth_rbo);
    qglRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    qglBindRenderbuffer(GL_RENDERBUFFER, 0);

    qglBindFramebuffer(GL_FRAMEBUFFER, FBO_REFLECT);
    qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_TEXTURE_2D, TEXNUM_PP_REFLECT, 0);
    qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                               GL_RENDERBUFFER, gl_static.reflect_depth_rbo);
    const GLenum status = qglCheckFramebufferStatus(GL_FRAMEBUFFER);
    qglBindFramebuffer(GL_FRAMEBUFFER, glr.framebuffer_bound ? FBO_SCENE : 0);

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        gl_static.reflect_width = 0;
        gl_static.reflect_height = 0;
        gl_static.reflect_hdr = false;
        return false;
    }

    gl_static.reflect_width = w;
    gl_static.reflect_height = h;
    gl_static.reflect_hdr = want_hdr;
    return true;
}

static void gl_partshape_changed(cvar_t *self)
{
    GL_InitParticleTexture();
}

/*
===============
GL_InitImages
===============
*/
void GL_InitImages(void)
{
    refraction_width = 0;
    refraction_height = 0;
    crt_fb_width = 0;
    crt_fb_height = 0;
    crt_fb_ready = false;
    crt_hist_fb_width = 0;
    crt_hist_fb_height = 0;
    crt_hist_fb_ready = false;
    menu_blur_half_w = 0;
    menu_blur_half_h = 0;
    menu_blur_level_w = 0;
    menu_blur_level_h = 0;
    menu_blur_fb_ready = false;
    gl_exposure_alloc_w = 0;
    gl_exposure_alloc_format = 0;
    gl_bloom_alloc_format = 0;
    gl_msaa_warned = false;

    gl_bilerp_chars = Cvar_Get("gl_bilerp_chars", "0", CVAR_ARCHIVE);
    gl_bilerp_chars->changed = gl_bilerp_chars_changed;
    gl_bilerp_pics = Cvar_Get("gl_bilerp_pics", "0", CVAR_ARCHIVE);
    gl_bilerp_pics->changed = gl_bilerp_pics_changed;
    gl_bilerp_skies = Cvar_Get("gl_bilerp_skies", "1", 0);
    gl_bilerp_skies->changed = gl_bilerp_skies_changed;
    gl_texturemode = Cvar_Get("gl_texturemode", "GL_LINEAR_MIPMAP_LINEAR", CVAR_ARCHIVE);
    r_texture_filter = Cvar_Get("r_texture_filter", gl_texturemode->default_string,
                                CVAR_ARCHIVE);
    R_CvarSync_Register(r_texture_filter, gl_texturemode, gl_texturemode_changed);
    gl_texturemode->generator = gl_texturemode_g;
    r_texture_filter->generator = gl_texturemode_g;
    gl_texturebits = Cvar_Get("gl_texturebits", "0", CVAR_FILES);
    gl_anisotropy = Cvar_Get("gl_anisotropy", va("%g", gl_config.max_anisotropy), 0);
    r_anisotropy = Cvar_Get("r_anisotropy", gl_anisotropy->string,
                            CVAR_ARCHIVE);
    R_CvarSync_Register(r_anisotropy, gl_anisotropy, gl_anisotropy_changed);
    gl_noscrap = Cvar_Get("gl_noscrap", "0", CVAR_FILES);
    gl_round_down = Cvar_Get("gl_round_down", "0", CVAR_FILES);
    gl_picmip = Cvar_Get("gl_picmip", "0", CVAR_FILES);
    r_picmip = Cvar_Get("r_picmip", gl_picmip->string, CVAR_ARCHIVE | CVAR_FILES);
    r_nomip = Cvar_Get("r_nomip", "0", CVAR_ARCHIVE | CVAR_FILES);
    r_picmip_filter = Cvar_Get("r_picmip_filter", "3", CVAR_ARCHIVE | CVAR_FILES);
    r_picmip_filter_legacy = Cvar_Get("r_picmipFilter", r_picmip_filter->string,
                                      CVAR_FILES | CVAR_NOARCHIVE);
    R_CvarSync_Register(r_picmip, gl_picmip, NULL);
    R_CvarSync_Register(r_picmip_filter, r_picmip_filter_legacy, NULL);
    gl_downsample_skins = Cvar_Get("gl_downsample_skins", "1", CVAR_FILES);
    gl_gamma_scale_pics = Cvar_Get("gl_gamma_scale_pics", "0", CVAR_FILES);
    gl_upscale_pcx = Cvar_Get("gl_upscale_pcx", "0", CVAR_FILES);
    gl_saturation = Cvar_Get("gl_saturation", "1", CVAR_FILES);
    r_texture_saturation = Cvar_Get("r_texture_saturation",
                                    gl_saturation->string,
                                    CVAR_ARCHIVE | CVAR_FILES);
    R_CvarSync_Register(r_texture_saturation, gl_saturation, gl_texture_saturation_changed);
    gl_intensity = Cvar_Get("intensity", "1", 0);
    gl_invert = Cvar_Get("gl_invert", "0", CVAR_FILES);
    gl_gamma = Cvar_Get("r_gamma", "1", CVAR_ARCHIVE);
    vid_gamma_legacy = Cvar_Get("vid_gamma", gl_gamma->string, CVAR_NOARCHIVE);
    gl_partshape = Cvar_Get("gl_partshape", "0", 0);
    gl_partshape->changed = gl_partshape_changed;
    gl_cubemaps = Cvar_Get("gl_cubemaps", "1", CVAR_FILES);
    r_gpu_compressed_textures = Cvar_Get("r_gpu_compressed_textures", "1", CVAR_ARCHIVE | CVAR_FILES);
    r_gpu_mipmaps = Cvar_Get("r_gpu_mipmaps", "1", CVAR_ARCHIVE | CVAR_FILES);

    // Modern shader path applies display gamma in real-time post-processing
    // (or hardware ramp when vid_hwgamma 1), so changing r_gamma / vid_gamma
    // never needs to reload map textures from disk.
    if (gl_static.use_shaders || (r_config.flags & QVF_GAMMARAMP)) {
        gl_gamma->flags &= ~CVAR_FILES;
        vid_gamma_legacy->flags &= ~CVAR_FILES;
    } else {
        gl_gamma->flags |= CVAR_FILES;
        vid_gamma_legacy->flags |= CVAR_FILES;
    }

    gl_gamma_alias_register();

    if (gl_static.use_shaders)
        gl_intensity->flags &= ~CVAR_FILES;
    else
        gl_intensity->flags |= CVAR_FILES;

    r_intensity = Cvar_Get("r_intensity", gl_intensity->string,
                           gl_intensity->flags | CVAR_ARCHIVE);
    R_CvarSync_Register(r_intensity, gl_intensity, NULL);

    gl_texturemode_changed(r_texture_filter);
    gl_texturebits_changed(gl_texturebits);
    gl_anisotropy_changed(r_anisotropy);

    IMG_Init();

    IMG_GetPalette();

    if (gl_upscale_pcx->integer)
        HQ2x_Init();

    GL_BuildIntensityTable();

    if (r_config.flags & QVF_GAMMARAMP)
        gl_gamma_changed(gl_gamma);
    else
        GL_BuildGammaTables();

    // This is material desaturation, not the full-scene post-process control.
    colorscale = Cvar_ClampValue(r_texture_saturation, 0, 1);
    bool use_texture_gamma = !gl_static.use_shaders &&
                             !(r_config.flags & QVF_GAMMARAMP);
    lightscale = (use_texture_gamma && !R_Gamma_IsIdentity(gl_gamma->value)) ||
                 (!gl_static.use_shaders && gl_intensity->value != 1.0f);

    qglGenTextures(NUM_AUTO_TEXTURES, gl_static.texnums);
    qglGenTextures(LM_MAX_LIGHTMAPS, lm.texnums);
    qglGenTextures(LM_MAX_LIGHTMAPS, lm.deluxe_texnums);

    if (gl_static.use_shaders) {
        qglGenRenderbuffers(1, &gl_static.renderbuffer);
        qglGenFramebuffers(FBO_COUNT, gl_static.framebuffers);
    }

    Scrap_Init();

    GL_InitDefaultTexture();
    GL_InitParticleTexture();
    GL_InitWhiteImage();
    GL_InitBeamTexture();
    GL_InitRawTexture();
    GL_InitCubemaps();

#if USE_DEBUG
    if (!Com_GameUsesQ1Runtime()) {
        r_charset = R_RegisterFont(Com_GameIsHeretic2() ? "misc/conchars" :
                                   Com_GameIsDaikatana() ? "dkchars" :
                                   Com_GameIsSoF() ? "/pics/console/conchars.m32" : "conchars");
    }
#endif

    GL_ShowErrors(__func__);
}

/*
===============
GL_ShutdownImages
===============
*/
void GL_ShutdownImages(void)
{
    gl_bilerp_chars->changed = NULL;
    gl_bilerp_pics->changed = NULL;
    gl_bilerp_skies->changed = NULL;
    R_CvarSync_Unregister(r_texture_filter, gl_texturemode);
    if (gl_texturemode && gl_texturemode->generator == gl_texturemode_g)
        gl_texturemode->generator = NULL;
    if (r_texture_filter && r_texture_filter->generator == gl_texturemode_g)
        r_texture_filter->generator = NULL;
    R_CvarSync_Unregister(r_anisotropy, gl_anisotropy);
    R_CvarSync_Unregister(r_picmip, gl_picmip);
    R_CvarSync_Unregister(r_picmip_filter, r_picmip_filter_legacy);
    R_CvarSync_Unregister(r_texture_saturation, gl_saturation);
    R_CvarSync_Unregister(gl_gamma, vid_gamma_legacy);
    R_CvarSync_Unregister(r_intensity, gl_intensity);
    gl_partshape->changed = NULL;

    // delete auto textures
    qglDeleteTextures(NUM_AUTO_TEXTURES, gl_static.texnums);
    qglDeleteTextures(LM_MAX_LIGHTMAPS, lm.texnums);
    qglDeleteTextures(LM_MAX_LIGHTMAPS, lm.deluxe_texnums);

    memset(gl_static.texnums, 0, sizeof(gl_static.texnums));
    memset(lm.texnums, 0, sizeof(lm.texnums));
    memset(lm.deluxe_texnums, 0, sizeof(lm.deluxe_texnums));
    lm.has_deluxemap = false;
    refraction_width = 0;
    refraction_height = 0;
    crt_fb_width = 0;
    crt_fb_height = 0;
    crt_fb_ready = false;
    crt_hist_fb_width = 0;
    crt_hist_fb_height = 0;
    crt_hist_fb_ready = false;
    menu_blur_half_w = 0;
    menu_blur_half_h = 0;
    menu_blur_level_w = 0;
    menu_blur_level_h = 0;
    menu_blur_fb_ready = false;
    gl_exposure_alloc_w = 0;
    gl_exposure_alloc_format = 0;
    gl_bloom_alloc_format = 0;
    gl_msaa_warned = false;

    // delete framebuffers
    if (gl_static.use_shaders) {
        qglDeleteFramebuffers(FBO_COUNT, gl_static.framebuffers);
        memset(gl_static.framebuffers, 0, sizeof(gl_static.framebuffers));

        qglDeleteRenderbuffers(1, &gl_static.renderbuffer);
        gl_static.renderbuffer = 0;
        if (gl_static.reflect_depth_rbo) {
            qglDeleteRenderbuffers(1, &gl_static.reflect_depth_rbo);
            gl_static.reflect_depth_rbo = 0;
        }
        GL_DeleteMsaaRenderbuffers();
    }
    gl_static.reflect_width = 0;
    gl_static.reflect_height = 0;
    gl_static.reflect_hdr = false;
    gl_static.decal_atlas_uploaded = false;
    gl_static.particle_atlas_uploaded = false;
    gl_static.liquid_atlas_uploaded = false;
    gl_static.liquid_ripple_dim = 0;
    gl_static.liquid_ripple_gen = 0;
    gl_static.liquid_haze_dim = 0;
    gl_static.liquid_haze_gen = 0;
    gl_static.refract_has_mips = false;
    memset(gl_static.efx_atlas_gen, 0, sizeof(gl_static.efx_atlas_gen));
    memset(gl_efx_slot_vram, 0, sizeof(gl_efx_slot_vram));
    gl_static.efx_atlas_vram_bytes = 0;
    R_EnhancedFX_ReportAtlasVram(0);
    if (gl_static.lm_nearest_sampler) {
        if (qglBindSampler)
            qglBindSampler(TMU_LIGHTMAP, 0);
        if (qglDeleteSamplers)
            qglDeleteSamplers(1, &gl_static.lm_nearest_sampler);
        gl_static.lm_nearest_sampler = 0;
    }

    gl_static.postfx_dof = false;
    gl_static.postfx_dof_allocated = false;
    glr.framebuffer_width = 0;
    glr.framebuffer_height = 0;
    glr.framebuffer_ok = false;

#if USE_DEBUG
    r_charset = 0;
#endif

    scrap_dirty = false;

    IMG_FreeAll();
    IMG_Shutdown();
}
