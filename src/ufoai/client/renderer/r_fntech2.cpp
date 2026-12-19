/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * UFO: Alien Invasion 2.5 modern renderer bridge to fnTech2 refexport_t.
 * Zero direct OpenGL calls: ALL 2D draws use R_UI_DrawGeometry and ALL 3D
 * draws (multi-tile BSP v78 with 8-level slicing & day/night lightmaps,
 * MD2+tag / MD3 / OBJ animated world & UI models, 3D Earth Geoscape globe,
 * 2D flat map, overlays, markers, particles, coronas, bounding boxes) use
 * R_Mesh3D_* so OpenGL and Vulkan render identically, including live
 * r_renderer switching.
 */

#include "../../ufoai_platform.h"

/* Pull in fnTech2 renderer types & entrypoints cleanly in global/C scope */
#include "r_fntech2_abi.h"

/* Re-include UFO:AI headers cleanly inside namespace ufoai */
#include "r_local.h"
#include "r_draw.h"
#include "r_font.h"
#include "r_geoscape.h"
#include "r_grass.h"
#include "r_light.h"
#include "r_main.h"
#include "r_matrix.h"
#include "r_mesh.h"
#include "r_mesh_anim.h"
#include "r_misc.h"
#include "r_particle.h"
#include "r_sphere.h"
#include "../cl_screen.h"
#include "../client.h"
#include "../battlescape/cl_particle.h"
#include "../battlescape/cl_view.h"
#include "../../shared/images.h"
#include "../../common/tracing.h"

namespace ufoai {

/* =========================================================================
 * External Globals Required by Ported UFO:AI Code
 * ========================================================================= */

rendererData_t refdef;
renderer_threadstate_t r_threadstate;
rstate_t r_state;
rconfig_t r_config;
rlocals_t r_locals;
lightmaps_t r_lightmaps;
ptl_t r_particleArray[MAX_PTLS];
int r_numParticles = 0;

const vec2_t default_texcoords[4] = {
    { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.0f, 1.0f }, { 1.0f, 1.0f }
};

cvar_t* r_drawworld;
cvar_t* r_drawentities;
cvar_t* r_nocull;
cvar_t* r_isometric;
cvar_t* r_anisotropic;
cvar_t* r_texture_lod;
cvar_t* r_materials;
cvar_t* r_overridematerial;
cvar_t* r_default_specular;
cvar_t* r_default_hardness;
cvar_t* r_screenshot_format;
cvar_t* r_screenshot_jpeg_quality;
cvar_t* r_lightmap;
cvar_t* r_debug_normals;
cvar_t* r_debug_tangents;
cvar_t* r_debug_lights;
cvar_t* r_ext_texture_compression;
cvar_t* r_checkerror;
cvar_t* r_particles;
cvar_t* r_showbox;
cvar_t* r_shadows;
cvar_t* r_stencilshadows;
cvar_t* r_drawbuffer;
cvar_t* r_driver;
cvar_t* r_swapinterval;
cvar_t* r_multisample;
cvar_t* r_threads;
cvar_t* r_wire;
cvar_t* r_vertexbuffers;
cvar_t* r_maxlightmap;
cvar_t* r_warp;
cvar_t* r_programs;
cvar_t* r_glsl_version;
cvar_t* r_postprocess;
cvar_t* r_shownormals;
cvar_t* r_bumpmap;
cvar_t* r_specular;
cvar_t* r_hardness;
cvar_t* r_parallax;
cvar_t* r_fog;
cvar_t* r_flares;
cvar_t* r_coronas;
cvar_t* r_dynamic_lights;
cvar_t* r_drawtags;

static cvar_t* r_texturemode;
static cvar_t* r_maxtexres;
static cvar_t* r_sphereDetails;

image_t* r_envmaptextures[MAX_ENVMAPTEXTURES];
image_t* r_flaretextures[NUM_FLARETEXTURES];
image_t* shadow;
image_t* r_noTexture;
image_t* r_warpTexture;
image_t* r_dummyTexture;
int r_numImages = 0;

sphere_t r_globeEarth;
sphere_t r_globeMoon;
sphere_t r_globeEarthAtmosphere;

/* =========================================================================
 * Internal State & Matrix Helpers
 * ========================================================================= */

static image_t g_images[MAX_GL_TEXTURES];
static uint32_t g_white_tex = 0;
static uint64_t g_raw_tex_serial = 0;

/* Keep CPU copies of procedurally uploaded images so live GL <-> VK switch preserves them */
struct DynamicImageBackup {
    std::vector<byte> rgba;
    int w = 0;
    int h = 0;
    bool repeat = false;
};
static DynamicImageBackup g_image_backups[MAX_GL_TEXTURES];

static vec4_t g_cur_color = { 1.0f, 1.0f, 1.0f, 1.0f };

static std::vector<clipRect_t> g_clip_stack;

struct Mat4 {
    float m[16];
};
static std::vector<Mat4> g_mat_stack;

static Mat4 mat4_identity() {
    Mat4 r = {{ 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 }};
    return r;
}

static Mat4 mat4_mul(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            r.m[col * 4 + row] =
                a.m[0 * 4 + row] * b.m[col * 4 + 0] +
                a.m[1 * 4 + row] * b.m[col * 4 + 1] +
                a.m[2 * 4 + row] * b.m[col * 4 + 2] +
                a.m[3 * 4 + row] * b.m[col * 4 + 3];
        }
    }
    return r;
}

static Mat4 mat4_translate(float x, float y, float z) {
    Mat4 r = mat4_identity();
    r.m[12] = x; r.m[13] = y; r.m[14] = z;
    return r;
}

static Mat4 mat4_scale(float x, float y, float z) {
    Mat4 r = mat4_identity();
    r.m[0] = x; r.m[5] = y; r.m[10] = z;
    return r;
}

static Mat4 mat4_rotate(float deg, float ax, float ay, float az) {
    float len = sqrtf(ax * ax + ay * ay + az * az);
    if (len < 1e-6f) return mat4_identity();
    ax /= len; ay /= len; az /= len;
    float rad = deg * (float)(M_PI / 180.0);
    float c = cosf(rad), s = sinf(rad), t = 1.0f - c;
    Mat4 r = mat4_identity();
    r.m[0] = t*ax*ax + c;     r.m[4] = t*ax*ay - s*az; r.m[8]  = t*ax*az + s*ay;
    r.m[1] = t*ax*ay + s*az;  r.m[5] = t*ay*ay + c;    r.m[9]  = t*ay*az - s*ax;
    r.m[2] = t*ax*az - s*ay;  r.m[6] = t*ay*az + s*ax; r.m[10] = t*az*az + c;
    return r;
}

static Mat4 mat4_ortho(float l, float r, float b, float t, float n, float f) {
    Mat4 m = {{0}};
    m.m[0]  =  2.0f / (r - l);
    m.m[5]  =  2.0f / (t - b);
    m.m[10] = -2.0f / (f - n);
    m.m[12] = -(r + l) / (r - l);
    m.m[13] = -(t + b) / (t - b);
    m.m[14] = -(f + n) / (f - n);
    m.m[15] =  1.0f;
    return m;
}

static Mat4 mat4_frustum(float l, float r, float b, float t, float n, float f) {
    Mat4 m = {{0}};
    m.m[0]  = (2.0f * n) / (r - l);
    m.m[5]  = (2.0f * n) / (t - b);
    m.m[8]  = (r + l) / (r - l);
    m.m[9]  = (t + b) / (t - b);
    m.m[10] = -(f + n) / (f - n);
    m.m[11] = -1.0f;
    m.m[14] = -(2.0f * f * n) / (f - n);
    return m;
}

static uint32_t pack_rgba(float r, float g, float b, float a) {
    auto cl = [](float v) -> uint32_t {
        if (v <= 0.0f) return 0u;
        if (v >= 1.0f) return 255u;
        return (uint32_t)(v * 255.0f + 0.5f);
    };
    return cl(r) | (cl(g) << 8) | (cl(b) << 16) | (cl(a) << 24);
}

static const clipRect_t* active_scissor() {
    return g_clip_stack.empty() ? nullptr : &g_clip_stack.back();
}

static const float* active_mat4() {
    return g_mat_stack.empty() ? nullptr : g_mat_stack.back().m;
}

static bool has_non_identity_mat() {
    if (g_mat_stack.empty()) return false;
    const float* m = g_mat_stack.back().m;
    static const float id[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
    return memcmp(m, id, sizeof(id)) != 0;
}

/* =========================================================================
 * Low-level Helpers Shared with r_font_ft2.cpp
 * ========================================================================= */

static uint32_t R_FnTech2_UploadRawRGBAEx(const char* name, int w, int h, const byte* rgba, bool repeat, bool linear_clamp) {
    if (!rgba || w <= 0 || h <= 0) return 0;
    ::imageflags_t flags = (::imageflags_t)(IF_PERMANENT | (repeat ? IF_REPEAT : IF_NONE));
    ::imagetype_t itype = (repeat || linear_clamp) ? ::IT_WALL : ::IT_PIC;
    ::qhandle_t hnd = ::R_RegisterRawImage(name, w, h, const_cast<byte*>(rgba), itype, flags);
    return (uint32_t)hnd;
}

uint32_t R_FnTech2_UploadRawRGBA(const char* name, int w, int h, const byte* rgba, bool repeat) {
    return R_FnTech2_UploadRawRGBAEx(name, w, h, rgba, repeat, false);
}

void R_FnTech2_FreeRawTexture(uint32_t handle) {
    if (handle && handle != g_white_tex) {
        ::R_UnregisterImage((::qhandle_t)handle);
    }
}

void R_FnTech2_GetCurrentColor(vec4_t out) {
    Vector4Copy(g_cur_color, out);
}

void R_FnTech2_DrawPixelQuad(float px, float py, float pw, float ph,
                             float s0, float t0, float s1, float t1,
                             uint32_t texhandle, const vec4_t color,
                             ::r_ui_blend_t blend = ::R_UI_BLEND_ALPHA) {
    if (pw == 0.0f || ph == 0.0f) return;
    const uint32_t rgba = pack_rgba(color[0], color[1], color[2], color[3]);
    ::r_ui_vertex_t v[4] = {
        { { px,      py      }, { s0, t0 }, rgba },
        { { px + pw, py      }, { s1, t0 }, rgba },
        { { px + pw, py + ph }, { s1, t1 }, rgba },
        { { px,      py + ph }, { s0, t1 }, rgba },
    };
    static const uint32_t idx[6] = { 0, 1, 2, 0, 2, 3 };
    ::R_UI_DrawGeometry(v, 4, idx, 6, 0.0f, 0.0f,
                        has_non_identity_mat() ? active_mat4() : nullptr,
                        (::qhandle_t)(texhandle ? texhandle : g_white_tex),
                        blend, active_scissor());
}

void R_FnTech2_DrawVirtualQuad(float vx, float vy, float vw, float vh,
                               float s0, float t0, float s1, float t1,
                               uint32_t texhandle, const vec4_t color) {
    R_FnTech2_DrawPixelQuad(vx * viddef.rx, vy * viddef.ry,
                            vw * viddef.rx, vh * viddef.ry,
                            s0, t0, s1, t1, texhandle, color);
}

/* =========================================================================
 * Image Registry (r_image.h)
 * ========================================================================= */

static bool image_type_repeats(imagetype_t type) {
    return type == it_world || type == it_wrappic || type == it_material ||
           type == it_skin || type == it_effect;
}

static bool rgba_has_alpha(const byte* rgba, int w, int h) {
    const size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; ++i) {
        if (rgba[i * 4 + 3] != 255) return true;
    }
    return false;
}

void R_LoadImage(const char* name, byte** pic, int* width, int* height) {
    if (pic) *pic = nullptr;
    if (width) *width = 0;
    if (height) *height = 0;
    if (!name || !*name) return;

    SDL_Surface* surf = Img_LoadImage(name);
    if (!surf || !surf->pixels || surf->w <= 0 || surf->h <= 0) {
        if (surf) SDL_FreeSurface(surf);
        return;
    }

    const int w = surf->w;
    const int h = surf->h;
    const int bpp = surf->format ? surf->format->BytesPerPixel : 4;
    byte* out = Mem_PoolAllocTypeN(byte, (size_t)w * (size_t)h * 4u, vid_imagePool);
    if (out) {
        const byte* src = (const byte*)surf->pixels;
        if (bpp == 4) {
            memcpy(out, src, (size_t)w * (size_t)h * 4u);
        } else if (bpp == 3) {
            for (int i = 0; i < w * h; ++i) {
                out[i * 4 + 0] = src[i * 3 + 0];
                out[i * 4 + 1] = src[i * 3 + 1];
                out[i * 4 + 2] = src[i * 3 + 2];
                out[i * 4 + 3] = 255;
            }
        } else {
            for (int i = 0; i < w * h; ++i) {
                byte v = src[i];
                out[i * 4 + 0] = v; out[i * 4 + 1] = v; out[i * 4 + 2] = v; out[i * 4 + 3] = 255;
            }
        }
        if (pic) *pic = out;
        else Mem_Free(out);
        if (width) *width = w;
        if (height) *height = h;
    }
    SDL_FreeSurface(surf);
}

static image_t* alloc_image_slot() {
    for (int i = 0; i < r_numImages; ++i) {
        if (g_images[i].texnum == 0 && g_images[i].name[0] == '\0')
            return &g_images[i];
    }
    if (r_numImages >= MAX_GL_TEXTURES) return nullptr;
    return &g_images[r_numImages++];
}

/* Cached image pointers invalidated in R_InitImages / R_ShutdownImages */
static image_t* s_corona_img = nullptr;
static image_t* s_halo_img = nullptr;
static char     s_globe_cache_map[64] = "";
static char     s_globe_cache_lod[16] = "";
static int      s_globe_cache_season = -1;
static image_t* s_globe_stars_img = nullptr;
static image_t* s_globe_earth_img = nullptr;
static image_t* s_globe_nations_img = nullptr;
static image_t* s_globe_nations_glow_img = nullptr;
static image_t* s_globe_xvi_img = nullptr;

static void reset_cached_images() {
    s_corona_img = nullptr;
    s_halo_img = nullptr;
    s_globe_cache_map[0] = '\0';
    s_globe_cache_lod[0] = '\0';
    s_globe_cache_season = -1;
    s_globe_stars_img = nullptr;
    s_globe_earth_img = nullptr;
    s_globe_nations_img = nullptr;
    s_globe_nations_glow_img = nullptr;
    s_globe_xvi_img = nullptr;
}

static image_t* get_corona_image() {
    if (!s_corona_img || !s_corona_img->texnum) {
        s_corona_img = R_FindImage("pics/sfx/corona", it_effect);
    }
    return (s_corona_img && s_corona_img->texnum) ? s_corona_img : nullptr;
}

static image_t* R_LoadImageDataInternal(const char* name, const byte* pic, int width, int height,
                                        imagetype_t type, bool save_backup) {
    if (!pic || width <= 0 || height <= 0) return r_noTexture;

    char norm[MAX_QPATH];
    if (name && *name) {
        Com_StripExtension(name, norm, sizeof(norm));
    } else {
        Q_strncpyz(norm, "**raw**", sizeof(norm));
    }

    image_t* img = R_GetImage(norm);
    if (!img) {
        img = alloc_image_slot();
        if (!img) return r_noTexture;
        OBJZERO(*img);
        Q_strncpyz(img->name, norm, sizeof(img->name));
    } else if (img->texnum) {
        R_FnTech2_FreeRawTexture(img->texnum);
        img->texnum = 0;
    }

    img->type = type;
    img->width = width;
    img->height = height;
    img->upload_width = width;
    img->upload_height = height;
    img->has_alpha = rgba_has_alpha(pic, width, height);

    const bool rep = image_type_repeats(type);
    char reg_name[MAX_QPATH + 32];
    snprintf(reg_name, sizeof(reg_name), "**ufoai_img_%d_%llu**",
             (int)(img - g_images), (unsigned long long)(++g_raw_tex_serial));
    img->texnum = R_FnTech2_UploadRawRGBA(reg_name, width, height, pic, rep);

    /* Save backup for procedural/dynamic images (disk-loaded images reload from VFS on backend switch) */
    int idx = (int)(img - g_images);
    if (idx >= 0 && idx < MAX_GL_TEXTURES && (save_backup || strncmp(img->name, "***", 3) == 0)) {
        g_image_backups[idx].rgba.assign(pic, pic + (size_t)width * (size_t)height * 4u);
        g_image_backups[idx].w = width;
        g_image_backups[idx].h = height;
        g_image_backups[idx].repeat = rep;
    }
    return img;
}

image_t* R_LoadImageData(const char* name, const byte* pic, int width, int height, imagetype_t type) {
    return R_LoadImageDataInternal(name, pic, width, height, type, true);
}

image_t* R_GetImage(const char* name) {
    if (!name || !*name) return nullptr;
    char norm[MAX_QPATH];
    Com_StripExtension(name, norm, sizeof(norm));
    for (int i = 0; i < r_numImages; ++i) {
        if (g_images[i].name[0] && Q_strcasecmp(g_images[i].name, norm) == 0)
            return &g_images[i];
    }
    return nullptr;
}

image_t* R_FindImage(const char* pname, imagetype_t type) {
    if (!pname || !*pname) return r_noTexture;

    char lname[MAX_QPATH];
    Com_StripExtension(pname, lname, sizeof(lname));
    FS_NormPath(lname);

    image_t* existing = R_GetImage(lname);
    if (existing) return existing;

    byte* pic = nullptr;
    int w = 0, h = 0;
    R_LoadImage(lname, &pic, &w, &h);
    if (!pic || w <= 0 || h <= 0) {
        /* Try with pics/ prefix if not already present */
        if (strncmp(lname, "pics/", 5) != 0 && (type == it_pic || type == it_wrappic)) {
            char alt[MAX_QPATH];
            Com_sprintf(alt, sizeof(alt), "pics/%s", lname);
            R_LoadImage(alt, &pic, &w, &h);
        }
    }
    if (!pic || w <= 0 || h <= 0) {
        return r_noTexture;
    }

    image_t* img = R_LoadImageDataInternal(lname, pic, w, h, type, false);
    Mem_Free(pic);
    return img ? img : r_noTexture;
}

const image_t* R_FindPics(const char* name) {
    if (!name || !*name) return nullptr;
    char full[MAX_QPATH];
    if (strncmp(name, "pics/", 5) == 0)
        Q_strncpyz(full, name, sizeof(full));
    else
        Com_sprintf(full, sizeof(full), "pics/%s", name);
    image_t* img = R_FindImage(full, it_pic);
    return (img && img != r_noTexture) ? img : nullptr;
}

bool R_ImageExists(const char* pname, ...) {
    char buf[MAX_QPATH];
    va_list ap;
    va_start(ap, pname);
    Q_vsnprintf(buf, sizeof(buf), pname, ap);
    va_end(ap);

    char stripped[MAX_QPATH];
    Com_StripExtension(buf, stripped, sizeof(stripped));
    if (R_GetImage(stripped)) return true;
    static const char* exts[] = { ".png", ".jpg", ".tga" };
    for (const char* ext : exts) {
        if (FS_CheckFile("%s%s", stripped, ext) != -1) return true;
    }
    return false;
}

image_t* R_GetImageAtIndex(int i) {
    if (i < 0 || i >= r_numImages) return nullptr;
    return &g_images[i];
}

int R_GetImageIndex(image_t* image) {
    if (!image || image < g_images || image >= g_images + MAX_GL_TEXTURES) return -1;
    return (int)(image - g_images);
}

void R_FreeImage(image_t* image) {
    if (!image || image == r_noTexture || image == r_dummyTexture) return;
    if (image == s_corona_img) s_corona_img = nullptr;
    if (image == s_halo_img) s_halo_img = nullptr;
    if (image == s_globe_stars_img || image == s_globe_earth_img ||
        image == s_globe_nations_img || image == s_globe_nations_glow_img ||
        image == s_globe_xvi_img) {
        s_globe_cache_map[0] = '\0';
        s_globe_cache_season = -1;
        s_globe_stars_img = s_globe_earth_img = s_globe_nations_img =
            s_globe_nations_glow_img = s_globe_xvi_img = nullptr;
    }
    if (image->texnum) {
        R_FnTech2_FreeRawTexture(image->texnum);
        image->texnum = 0;
    }
    int idx = R_GetImageIndex(image);
    if (idx >= 0 && idx < MAX_GL_TEXTURES) {
        std::vector<byte>().swap(g_image_backups[idx].rgba);
        g_image_backups[idx].w = 0;
        g_image_backups[idx].h = 0;
    }
    OBJZERO(*image);
}

void R_FreeWorldImages(void) {
    for (int i = 0; i < r_numImages; ++i) {
        if (g_images[i].type >= it_world && g_images[i].texnum) {
            R_FreeImage(&g_images[i]);
        }
    }
}

void R_ImageClearMaterials(void) {
    for (int i = 0; i < r_numImages; ++i) {
        OBJZERO(g_images[i].material);
    }
}

void R_UploadAlpha(const image_t* image, const byte* alphaData) {
    if (!image || !image->texnum || !alphaData || image->width <= 0 || image->height <= 0)
        return;
    const size_t n = (size_t)image->width * (size_t)image->height;
    std::vector<byte> rgba(n * 4u);
    for (size_t i = 0; i < n; ++i) {
        rgba[i * 4 + 0] = 255;
        rgba[i * 4 + 1] = 255;
        rgba[i * 4 + 2] = 255;
        rgba[i * 4 + 3] = alphaData[i];
    }
    ::R_UpdateImageRGBA((::qhandle_t)image->texnum, image->width, image->height, rgba.data());
    int idx = (int)(image - g_images);
    if (idx >= 0 && idx < MAX_GL_TEXTURES) {
        g_image_backups[idx].rgba = std::move(rgba);
        g_image_backups[idx].w = image->width;
        g_image_backups[idx].h = image->height;
    }
}

int R_UploadData(const char* name, unsigned* frame, int width, int height) {
    if (!frame || width <= 0 || height <= 0) return 0;
    image_t* img = R_GetImage(name);
    if (img && img->texnum && img->width == width && img->height == height) {
        ::R_UpdateImageRGBA((::qhandle_t)img->texnum, width, height, (const byte*)frame);
        int idx = R_GetImageIndex(img);
        if (idx >= 0 && idx < MAX_GL_TEXTURES) {
            const byte* b = (const byte*)frame;
            g_image_backups[idx].rgba.assign(b, b + (size_t)width * (size_t)height * 4u);
            g_image_backups[idx].w = width;
            g_image_backups[idx].h = height;
        }
        return (int)img->texnum;
    }
    img = R_LoadImageData(name, (const byte*)frame, width, height, it_pic);
    return img ? (int)img->texnum : 0;
}

void R_UploadTexture(const unsigned* data, int width, int height, image_t* image) {
    if (!data || !image || width <= 0 || height <= 0) return;
    const bool rep = image_type_repeats(image->type);
    const int idx = (int)(image - g_images);
    if (idx >= 0 && idx < MAX_GL_TEXTURES) {
        const byte* b = (const byte*)data;
        g_image_backups[idx].rgba.assign(b, b + (size_t)width * (size_t)height * 4u);
        g_image_backups[idx].w = width;
        g_image_backups[idx].h = height;
        g_image_backups[idx].repeat = rep;
    }
    if (image->texnum && image->width == width && image->height == height) {
        ::R_UpdateImageRGBA((::qhandle_t)image->texnum, width, height, (const byte*)data);
        return;
    }
    if (image->texnum) R_FnTech2_FreeRawTexture(image->texnum);
    image->width = image->upload_width = width;
    image->height = image->upload_height = height;
    char reg_name[64];
    snprintf(reg_name, sizeof(reg_name), "**ufoai_up_%llu**", (unsigned long long)(++g_raw_tex_serial));
    image->texnum = R_FnTech2_UploadRawRGBA(reg_name, width, height, (const byte*)data, rep);
}

void R_SoftenTexture(byte* in, int width, int height, int bpp) {
    if (!in || width < 3 || height < 3 || bpp < 1 || bpp > 4) return;
    std::vector<byte> tmp((size_t)width * (size_t)height * (size_t)bpp);
    memcpy(tmp.data(), in, tmp.size());
    for (int y = 1; y < height - 1; ++y) {
        for (int x = 1; x < width - 1; ++x) {
            for (int c = 0; c < bpp; ++c) {
                int sum =
                    tmp[((y - 1) * width + x) * bpp + c] +
                    tmp[((y + 1) * width + x) * bpp + c] +
                    tmp[(y * width + (x - 1)) * bpp + c] +
                    tmp[(y * width + (x + 1)) * bpp + c] +
                    tmp[(y * width + x) * bpp + c] * 4;
                in[(y * width + x) * bpp + c] = (byte)(sum >> 3);
            }
        }
    }
}

void R_GetScaledTextureSize(int width, int height, int* scaledWidth, int* scaledHeight) {
    if (scaledWidth) *scaledWidth = width;
    if (scaledHeight) *scaledHeight = height;
}

void R_ScaleTexture(const unsigned* in, int inwidth, int inheight, unsigned* out, int outwidth, int outheight) {
    if (!in || !out || inwidth <= 0 || inheight <= 0 || outwidth <= 0 || outheight <= 0) return;
    for (int y = 0; y < outheight; ++y) {
        int sy = (y * inheight) / outheight;
        for (int x = 0; x < outwidth; ++x) {
            int sx = (x * inwidth) / outwidth;
            out[y * outwidth + x] = in[sy * inwidth + sx];
        }
    }
}

image_t* R_RenderToTexture(const char* /*name*/, int /*x*/, int /*y*/, int /*w*/, int /*h*/) {
    return r_noTexture;
}

void R_ImageList_f(void) {
    Com_Printf("UFO:AI loaded images: %d\n", r_numImages);
}

static void create_builtin_images() {
    static const byte white[4] = { 255, 255, 255, 255 };
    g_white_tex = R_FnTech2_UploadRawRGBA("**ufoai_white**", 1, 1, white, true);

    static byte checker[16 * 16 * 4];
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            bool on = ((x >> 2) ^ (y >> 2)) & 1;
            byte* p = &checker[(y * 16 + x) * 4];
            p[0] = on ? 180 : 60; p[1] = on ? 180 : 60; p[2] = on ? 180 : 60; p[3] = 255;
        }
    }
    r_noTexture = R_LoadImageData("***r_notexture***", checker, 16, 16, it_pic);
    r_dummyTexture = R_LoadImageData("***r_dummy***", white, 1, 1, it_pic);
    r_warpTexture = R_FindImage("pics/sfx/water", it_wrappic);
    if (!r_warpTexture || r_warpTexture == r_noTexture) r_warpTexture = r_dummyTexture;
    shadow = R_FindImage("pics/sfx/shadow", it_effect);
    for (int i = 0; i < MAX_ENVMAPTEXTURES; ++i)
        r_envmaptextures[i] = R_FindImage(va("pics/envmaps/envmap_%i", i), it_effect);
    for (int i = 0; i < NUM_FLARETEXTURES; ++i)
        r_flaretextures[i] = R_FindImage(va("pics/flares/flare_%i", i), it_effect);
}

void R_InitImages(void) {
    OBJZERO(g_images);
    for (int i = 0; i < MAX_GL_TEXTURES; ++i) {
        std::vector<byte>().swap(g_image_backups[i].rgba);
        g_image_backups[i].w = 0;
        g_image_backups[i].h = 0;
    }
    reset_cached_images();
    r_numImages = 0;
    create_builtin_images();
}

void R_ShutdownImages(void) {
    for (int i = 0; i < r_numImages; ++i) {
        if (g_images[i].texnum) {
            R_FnTech2_FreeRawTexture(g_images[i].texnum);
            g_images[i].texnum = 0;
        }
    }
    for (int i = 0; i < MAX_GL_TEXTURES; ++i) {
        std::vector<byte>().swap(g_image_backups[i].rgba);
        g_image_backups[i].w = 0;
        g_image_backups[i].h = 0;
    }
    if (g_white_tex) {
        ::R_UnregisterImage((::qhandle_t)g_white_tex);
        g_white_tex = 0;
    }
    reset_cached_images();
    r_numImages = 0;
    r_noTexture = nullptr;
    r_dummyTexture = nullptr;
    r_warpTexture = nullptr;
    shadow = nullptr;
}

void R_ReloadImages(void) {
    /* Re-upload all resident images after an OpenGL <-> Vulkan backend switch */
    static const byte white[4] = { 255, 255, 255, 255 };
    g_white_tex = R_FnTech2_UploadRawRGBA("**ufoai_white**", 1, 1, white, true);

    for (int i = 0; i < r_numImages; ++i) {
        image_t* img = &g_images[i];
        if (!img->name[0]) continue;
        img->texnum = 0;
        if (!g_image_backups[i].rgba.empty() && g_image_backups[i].w > 0 && g_image_backups[i].h > 0) {
            char reg_name[MAX_QPATH + 32];
            snprintf(reg_name, sizeof(reg_name), "**ufoai_re_%d_%llu**",
                     i, (unsigned long long)(++g_raw_tex_serial));
            img->texnum = R_FnTech2_UploadRawRGBA(reg_name, g_image_backups[i].w,
                                                  g_image_backups[i].h,
                                                  g_image_backups[i].rgba.data(),
                                                  g_image_backups[i].repeat);
            continue;
        }
        byte* pic = nullptr;
        int w = 0, h = 0;
        R_LoadImage(img->name, &pic, &w, &h);
        if ((!pic || w <= 0 || h <= 0) && strncmp(img->name, "pics/", 5) != 0 &&
            (img->type == it_pic || img->type == it_wrappic)) {
            char alt[MAX_QPATH];
            Com_sprintf(alt, sizeof(alt), "pics/%s", img->name);
            R_LoadImage(alt, &pic, &w, &h);
        }
        if (pic && w > 0 && h > 0) {
            char reg_name[MAX_QPATH + 32];
            snprintf(reg_name, sizeof(reg_name), "**ufoai_re_%d_%llu**",
                     i, (unsigned long long)(++g_raw_tex_serial));
            img->texnum = R_FnTech2_UploadRawRGBA(reg_name, w, h, pic, image_type_repeats(img->type));
            img->width = img->upload_width = w;
            img->height = img->upload_height = h;
            Mem_Free(pic);
        }
    }
}

void R_TextureMode(const char* /*string*/) {}
void R_TextureAlphaMode(const char* /*string*/) {}
void R_TextureSolidMode(const char* /*string*/) {}

/* =========================================================================
 * Lightmap Atlas Builder (r_lightmap.h)
 * ========================================================================= */

static const int LM_ATLAS_SIZE = 512;
static std::vector<uint32_t> g_lm_handles;
static std::vector<std::vector<byte>> g_lm_pages_rgba;
static int g_lm_allocated[LM_ATLAS_SIZE];
static std::vector<byte> g_lm_cur_rgba;
static bool g_lm_dirty = false;

static void lm_flush_page() {
    if (!g_lm_dirty) return;
    char name[64];
    snprintf(name, sizeof(name), "**ufoai_lm_%zu_%llu**",
             g_lm_handles.size(), (unsigned long long)(++g_raw_tex_serial));
    uint32_t h = R_FnTech2_UploadRawRGBAEx(name, LM_ATLAS_SIZE, LM_ATLAS_SIZE, g_lm_cur_rgba.data(), false, true);
    g_lm_handles.push_back(h);
    g_lm_pages_rgba.push_back(g_lm_cur_rgba);
    memset(g_lm_allocated, 0, sizeof(g_lm_allocated));
    g_lm_cur_rgba.assign((size_t)LM_ATLAS_SIZE * LM_ATLAS_SIZE * 4u, 255);
    g_lm_dirty = false;
}

static bool lm_alloc_block(int w, int h, int* out_x, int* out_y) {
    int best = LM_ATLAS_SIZE;
    for (int i = 0; i <= LM_ATLAS_SIZE - w; ++i) {
        int best2 = 0;
        int j = 0;
        for (; j < w; ++j) {
            if (g_lm_allocated[i + j] >= best) break;
            if (g_lm_allocated[i + j] > best2) best2 = g_lm_allocated[i + j];
        }
        if (j == w) {
            *out_x = i;
            *out_y = best = best2;
        }
    }
    if (best + h > LM_ATLAS_SIZE) return false;
    for (int i = 0; i < w; ++i) g_lm_allocated[*out_x + i] = best + h;
    return true;
}

static void clear_surface_flares_list();

void R_BeginBuildingLightmaps(void) {
    clear_surface_flares_list();
    for (uint32_t h : g_lm_handles) R_FnTech2_FreeRawTexture(h);
    g_lm_handles.clear();
    g_lm_pages_rgba.clear();
    memset(g_lm_allocated, 0, sizeof(g_lm_allocated));
    g_lm_cur_rgba.assign((size_t)LM_ATLAS_SIZE * LM_ATLAS_SIZE * 4u, 255);
    g_lm_dirty = false;
    r_lightmaps.size = LM_ATLAS_SIZE;
}

void R_CreateSurfaceLightmap(mBspSurface_t* surf) {
    if (!surf || (surf->flags & MSURF_LIGHTMAP) == 0) return;
    const int scale = surf->lightmap_scale > 0 ? surf->lightmap_scale : 16;
    const int smax = (int)(surf->stextents[0] / scale) + 1;
    const int tmax = (int)(surf->stextents[1] / scale) + 1;
    if (smax <= 0 || tmax <= 0 || smax > LM_ATLAS_SIZE || tmax > LM_ATLAS_SIZE) {
        Vector4Set(surf->lightColor, 1.0f, 1.0f, 1.0f, 1.0f);
        return;
    }

    int sx = 0, sy = 0;
    if (!lm_alloc_block(smax, tmax, &sx, &sy)) {
        lm_flush_page();
        if (!lm_alloc_block(smax, tmax, &sx, &sy)) {
            Vector4Set(surf->lightColor, 1.0f, 1.0f, 1.0f, 1.0f);
            return;
        }
    }

    surf->light_s = sx;
    surf->light_t = sy;
    surf->lightmap_texnum = (int)g_lm_handles.size() + 1; /* 1-based page index resolved in EndBuildingLightmaps */
    surf->deluxemap_texnum = 0;

    byte* l = surf->lightmap = Mem_PoolAllocTypeN(byte, smax * tmax * 3, vid_lightPool);
    int avg[3] = { 0, 0, 0 };
    const byte* src = surf->samples;

    for (int t = 0; t < tmax; ++t) {
        for (int s = 0; s < smax; ++s) {
            byte r = 255, g = 255, b = 255;
            if (src) {
                r = src[0]; g = src[1]; b = src[2];
                src += 6; /* RGB lightmap + XYZ deluxemap interleaved in UFO:AI BSP v78 */
            }
            l[0] = r; l[1] = g; l[2] = b; l += 3;
            avg[0] += r; avg[1] += g; avg[2] += b;

            byte* dst = &g_lm_cur_rgba[((size_t)(sy + t) * LM_ATLAS_SIZE + (size_t)(sx + s)) * 4u];
            dst[0] = r; dst[1] = g; dst[2] = b; dst[3] = 255;
        }
    }
    const float inv = 1.0f / (float)(smax * tmax * 255);
    Vector4Set(surf->lightColor, avg[0] * inv, avg[1] * inv, avg[2] * inv, 1.0f);
    g_lm_dirty = true;
}

void R_EndBuildingLightmaps(void) {
    lm_flush_page();
    /* Rewrite 1-based page index -> real fnTech2 texture handle.
     * Note: r_model_brush.cpp already computed exact unshifted lmtexcoords
     * using r_lightmaps.size and surf->light_s/light_t before applying RMA tile shift. */
    for (int tile = 0; tile < r_numMapTiles; ++tile) {
        model_t* mod = r_mapTiles[tile];
        if (!mod) continue;
        mBspModel_t* bsp = &mod->bsp;
        for (int s = 0; s < bsp->numsurfaces; ++s) {
            mBspSurface_t* surf = &bsp->surfaces[s];
            int page_idx = surf->lightmap_texnum - 1;
            if (page_idx >= 0 && page_idx < (int)g_lm_handles.size()) {
                surf->lightmap_texnum = (int)g_lm_handles[(size_t)page_idx];
            } else {
                surf->lightmap_texnum = 0;
            }
        }
    }
    /* Completed lightmap pages live in g_lm_pages_rgba; release the 1 MiB builder scratch page */
    std::vector<byte>().swap(g_lm_cur_rgba);
}

static void lm_reload_after_renderer_restart() {
    std::vector<uint32_t> old_handles = g_lm_handles;
    for (size_t i = 0; i < g_lm_pages_rgba.size(); ++i) {
        char name[64];
        snprintf(name, sizeof(name), "**ufoai_lm_re_%zu_%llu**",
                 i, (unsigned long long)(++g_raw_tex_serial));
        g_lm_handles[i] = R_FnTech2_UploadRawRGBAEx(name, LM_ATLAS_SIZE, LM_ATLAS_SIZE,
                                                    g_lm_pages_rgba[i].data(), false, true);
    }
    /* Remap surface lightmap_texnums */
    for (int tile = 0; tile < r_numMapTiles; ++tile) {
        model_t* mod = r_mapTiles[tile];
        if (!mod) continue;
        for (int s = 0; s < mod->bsp.numsurfaces; ++s) {
            int old_h = mod->bsp.surfaces[s].lightmap_texnum;
            if (!old_h) continue;
            for (size_t i = 0; i < old_handles.size(); ++i) {
                if ((int)old_handles[i] == old_h) {
                    mod->bsp.surfaces[s].lightmap_texnum = (int)g_lm_handles[i];
                    break;
                }
            }
        }
    }
}

/* =========================================================================
 * 2D Drawing, Matrix Stack, and Clip Stack (r_draw.h, r_matrix.h)
 * ========================================================================= */

void R_Color(const vec4_t rgba) {
    if (rgba) {
        Vector4Copy(rgba, g_cur_color);
    } else {
        Vector4Set(g_cur_color, 1.0f, 1.0f, 1.0f, 1.0f);
    }
}

void R_PushMatrix(void) {
    if (g_mat_stack.empty()) g_mat_stack.push_back(mat4_identity());
    else g_mat_stack.push_back(g_mat_stack.back());
}

void R_PopMatrix(void) {
    if (!g_mat_stack.empty()) g_mat_stack.pop_back();
}

void R_Transform(const vec3_t transform, const vec3_t rotate, const vec3_t scale) {
    if (g_mat_stack.empty()) g_mat_stack.push_back(mat4_identity());
    Mat4& cur = g_mat_stack.back();
    if (transform) {
        cur = mat4_mul(cur, mat4_translate(transform[0],
                                           transform[1],
                                           transform[2]));
    }
    if (rotate) {
        if (rotate[2] != 0.0f) cur = mat4_mul(cur, mat4_rotate(rotate[2], 0, 0, 1));
        if (rotate[1] != 0.0f) cur = mat4_mul(cur, mat4_rotate(rotate[1], 0, 1, 0));
        if (rotate[0] != 0.0f) cur = mat4_mul(cur, mat4_rotate(rotate[0], 1, 0, 0));
    }
    if (scale) {
        cur = mat4_mul(cur, mat4_scale(scale[0], scale[1], scale[2]));
    }
}

void R_PushClipRect(int x, int y, int width, int height) {
    clipRect_t r;
    r.left   = (int)floorf((float)x * viddef.rx);
    r.top    = (int)floorf((float)y * viddef.ry);
    r.right  = (int)ceilf((float)(x + width) * viddef.rx);
    r.bottom = (int)ceilf((float)(y + height) * viddef.ry);
    if (!g_clip_stack.empty()) {
        const clipRect_t& prev = g_clip_stack.back();
        if (r.left   < prev.left)   r.left   = prev.left;
        if (r.top    < prev.top)    r.top    = prev.top;
        if (r.right  > prev.right)  r.right  = prev.right;
        if (r.bottom > prev.bottom) r.bottom = prev.bottom;
        if (r.right  < r.left) r.right  = r.left;
        if (r.bottom < r.top)  r.bottom = r.top;
    }
    g_clip_stack.push_back(r);
}

void R_PopClipRect(void) {
    if (!g_clip_stack.empty()) g_clip_stack.pop_back();
}

void R_CleanupDepthBuffer(int x, int y, int width, int height) {
    ::r_mesh3d_view_t v;
    memset(&v, 0, sizeof(v));
    v.x = (int)floorf((float)x * viddef.rx);
    v.y = (int)floorf((float)y * viddef.ry);
    v.width = std::max(1, (int)ceilf((float)width * viddef.rx));
    v.height = std::max(1, (int)ceilf((float)height * viddef.ry));
    v.clear_depth = true;
    Mat4 id = mat4_identity();
    memcpy(v.proj_matrix, id.m, sizeof(id.m));
    memcpy(v.view_matrix, id.m, sizeof(id.m));
    ::R_Mesh3D_BeginView(&v);
    ::R_Mesh3D_EndView();
}

void R_DrawImage(float x, float y, const image_t* image) {
    if (!image || !image->texnum) return;
    R_FnTech2_DrawVirtualQuad(x, y, (float)image->width, (float)image->height,
                              0.0f, 0.0f, 1.0f, 1.0f, image->texnum, g_cur_color);
}

void R_DrawStretchImage(float x, float y, int w, int h, const image_t* image) {
    if (!image || !image->texnum) return;
    R_FnTech2_DrawVirtualQuad(x, y, (float)w, (float)h,
                              0.0f, 0.0f, 1.0f, 1.0f, image->texnum, g_cur_color);
}

const image_t* R_DrawImageArray(const vec2_t texcoords[4], const vec2_t verts[4], const image_t* image) {
    if (!image || !image->texnum || !texcoords || !verts) return nullptr;
    const uint32_t rgba = pack_rgba(g_cur_color[0], g_cur_color[1], g_cur_color[2], g_cur_color[3]);
    ::r_ui_vertex_t v[4];
    for (int i = 0; i < 4; ++i) {
        v[i].pos[0] = verts[i][0];
        v[i].pos[1] = verts[i][1];
        v[i].uv[0]  = texcoords[i][0];
        v[i].uv[1]  = texcoords[i][1];
        v[i].rgba   = rgba;
    }
    /* UFO:AI R_DrawImageArray uses GL_TRIANGLE_FAN / quad order (0,1,2,3) */
    static const uint32_t idx[6] = { 0, 1, 2, 0, 2, 3 };
    ::R_UI_DrawGeometry(v, 4, idx, 6, 0.0f, 0.0f,
                        has_non_identity_mat() ? active_mat4() : nullptr,
                        (::qhandle_t)image->texnum, ::R_UI_BLEND_ALPHA, active_scissor());
    return image;
}

void R_DrawTexture(int texnum, int x, int y, int w, int h) {
    if (texnum <= 0) return;
    R_FnTech2_DrawPixelQuad((float)x, (float)y, (float)w, (float)h,
                            0.0f, 0.0f, 1.0f, 1.0f, (uint32_t)texnum, g_cur_color);
}

void R_DrawFill(int x, int y, int w, int h, const vec4_t color) {
    const float* c = color ? color : g_cur_color;
    R_FnTech2_DrawVirtualQuad((float)x, (float)y, (float)w, (float)h,
                              0.0f, 0.0f, 1.0f, 1.0f, g_white_tex, c);
}

void R_DrawFills(void) {}
void R_DrawChars(void) {}

void R_DrawChar(int x, int y, int c, uint32_t color) {
    if (c <= 32 || c >= 127) return;
    char s[2] = { (char)c, '\0' };
    vec4_t saved, col;
    Vector4Copy(g_cur_color, saved);
    col[0] = (float)(color & 0xFF) / 255.0f;
    col[1] = (float)((color >> 8) & 0xFF) / 255.0f;
    col[2] = (float)((color >> 16) & 0xFF) / 255.0f;
    col[3] = (float)((color >> 24) & 0xFF) / 255.0f;
    if (col[3] <= 0.0f) col[3] = 1.0f;
    R_Color(col);
    R_FontDrawString("f_small", ALIGN_UL, (int)((float)x / std::max(viddef.rx, 0.01f)),
                     (int)((float)y / std::max(viddef.ry, 0.01f)),
                     0, 0, 14, s, 1, 0, nullptr, LONGLINES_CHOP);
    R_Color(saved);
}

static void append_pixel_segment(std::vector<::r_ui_vertex_t>& verts,
                                 std::vector<uint32_t>& idx,
                                 float x0, float y0, float x1, float y1,
                                 float thickness, uint32_t rgba) {
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    if (len2 < 1e-8f) return;
    float inv_len = 1.0f / sqrtf(len2);
    float half = std::max(0.5f, thickness * 0.5f);
    float nx = (-dy * inv_len) * half;
    float ny = ( dx * inv_len) * half;
    const uint32_t base = (uint32_t)verts.size();
    verts.push_back({ { x0 + nx, y0 + ny }, { 0.0f, 0.0f }, rgba });
    verts.push_back({ { x1 + nx, y1 + ny }, { 1.0f, 0.0f }, rgba });
    verts.push_back({ { x1 - nx, y1 - ny }, { 1.0f, 1.0f }, rgba });
    verts.push_back({ { x0 - nx, y0 - ny }, { 0.0f, 1.0f }, rgba });
    idx.push_back(base + 0u);
    idx.push_back(base + 1u);
    idx.push_back(base + 2u);
    idx.push_back(base + 0u);
    idx.push_back(base + 2u);
    idx.push_back(base + 3u);
}

static void draw_pixel_segment(float x0, float y0, float x1, float y1, float thickness, const vec4_t col) {
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    if (len2 < 1e-8f) return;
    float inv_len = 1.0f / sqrtf(len2);
    float half = std::max(0.5f, thickness * 0.5f);
    float nx = (-dy * inv_len) * half;
    float ny = ( dx * inv_len) * half;
    uint32_t rgba = pack_rgba(col[0], col[1], col[2], col[3]);
    ::r_ui_vertex_t v[4] = {
        { { x0 + nx, y0 + ny }, { 0, 0 }, rgba },
        { { x1 + nx, y1 + ny }, { 1, 0 }, rgba },
        { { x1 - nx, y1 - ny }, { 1, 1 }, rgba },
        { { x0 - nx, y0 - ny }, { 0, 1 }, rgba },
    };
    static const uint32_t idx[6] = { 0, 1, 2, 0, 2, 3 };
    ::R_UI_DrawGeometry(v, 4, idx, 6, 0.0f, 0.0f,
                        has_non_identity_mat() ? active_mat4() : nullptr,
                        (::qhandle_t)g_white_tex, ::R_UI_BLEND_ALPHA, active_scissor());
}

void R_DrawRect(int x, int y, int w, int h, const vec4_t color, float lineWidth, int /*pattern*/) {
    const float* c = color ? color : g_cur_color;
    float lw = std::max(1.0f, lineWidth);
    float px = (float)x * viddef.rx;
    float py = (float)y * viddef.ry;
    float pw = (float)w * viddef.rx;
    float ph = (float)h * viddef.ry;
    uint32_t rgba = pack_rgba(c[0], c[1], c[2], c[3]);
    static std::vector<::r_ui_vertex_t> verts;
    static std::vector<uint32_t> idx;
    verts.clear();
    idx.clear();
    append_pixel_segment(verts, idx, px,      py,      px + pw, py,      lw, rgba);
    append_pixel_segment(verts, idx, px + pw, py,      px + pw, py + ph, lw, rgba);
    append_pixel_segment(verts, idx, px + pw, py + ph, px,      py + ph, lw, rgba);
    append_pixel_segment(verts, idx, px,      py + ph, px,      py,      lw, rgba);
    if (!idx.empty()) {
        ::R_UI_DrawGeometry(verts.data(), (uint32_t)verts.size(), idx.data(), (uint32_t)idx.size(),
                            0.0f, 0.0f, has_non_identity_mat() ? active_mat4() : nullptr,
                            (::qhandle_t)g_white_tex, ::R_UI_BLEND_ALPHA, active_scissor());
    }
}

void R_DrawLine(int* verts, float thickness) {
    if (!verts) return;
    draw_pixel_segment((float)verts[0] * viddef.rx, (float)verts[1] * viddef.ry,
                       (float)verts[2] * viddef.rx, (float)verts[3] * viddef.ry,
                       std::max(1.0f, thickness), g_cur_color);
}

static void draw_line_chain(int points, const int* pts, bool closed) {
    if (!pts || points < 2) return;
    uint32_t rgba = pack_rgba(g_cur_color[0], g_cur_color[1], g_cur_color[2], g_cur_color[3]);
    static std::vector<::r_ui_vertex_t> verts;
    static std::vector<uint32_t> idx;
    verts.clear();
    idx.clear();
    const size_t segs = (size_t)(points - 1 + (closed ? 1 : 0));
    verts.reserve(segs * 4u);
    idx.reserve(segs * 6u);
    for (int i = 0; i < points - 1; ++i) {
        append_pixel_segment(verts, idx,
                             (float)pts[i * 2 + 0] * viddef.rx, (float)pts[i * 2 + 1] * viddef.ry,
                             (float)pts[(i + 1) * 2 + 0] * viddef.rx, (float)pts[(i + 1) * 2 + 1] * viddef.ry,
                             1.5f, rgba);
    }
    if (closed) {
        append_pixel_segment(verts, idx,
                             (float)pts[(points - 1) * 2 + 0] * viddef.rx,
                             (float)pts[(points - 1) * 2 + 1] * viddef.ry,
                             (float)pts[0] * viddef.rx,
                             (float)pts[1] * viddef.ry,
                             1.5f, rgba);
    }
    if (!idx.empty()) {
        ::R_UI_DrawGeometry(verts.data(), (uint32_t)verts.size(), idx.data(), (uint32_t)idx.size(),
                            0.0f, 0.0f, has_non_identity_mat() ? active_mat4() : nullptr,
                            (::qhandle_t)g_white_tex, ::R_UI_BLEND_ALPHA, active_scissor());
    }
}

void R_DrawLineStrip(int points, int* verts) {
    draw_line_chain(points, verts, false);
}

void R_DrawLineLoop(int points, int* verts) {
    draw_line_chain(points, verts, true);
}

void R_DrawPolygon(int points, int* verts) {
    if (!verts || points < 3) return;
    uint32_t rgba = pack_rgba(g_cur_color[0], g_cur_color[1], g_cur_color[2], g_cur_color[3]);
    static std::vector<::r_ui_vertex_t> v;
    static std::vector<uint32_t> idx;
    v.resize((size_t)points);
    for (int i = 0; i < points; ++i) {
        v[(size_t)i].pos[0] = (float)verts[i * 2 + 0] * viddef.rx;
        v[(size_t)i].pos[1] = (float)verts[i * 2 + 1] * viddef.ry;
        v[(size_t)i].uv[0]  = 0.0f;
        v[(size_t)i].uv[1]  = 0.0f;
        v[(size_t)i].rgba   = rgba;
    }
    idx.clear();
    idx.reserve((size_t)(points - 2) * 3u);
    for (int i = 1; i < points - 1; ++i) {
        idx.push_back(0);
        idx.push_back((uint32_t)i);
        idx.push_back((uint32_t)(i + 1));
    }
    ::R_UI_DrawGeometry(v.data(), (uint32_t)v.size(), idx.data(), (uint32_t)idx.size(),
                        0.0f, 0.0f, has_non_identity_mat() ? active_mat4() : nullptr,
                        (::qhandle_t)g_white_tex, ::R_UI_BLEND_ALPHA, active_scissor());
}

void R_DrawCircle(float radius, const vec4_t color, float thickness, const vec3_t shift) {
    const float* c = color ? color : g_cur_color;
    const float cx = shift ? shift[0] * viddef.rx : 0.0f;
    const float cy = shift ? shift[1] * viddef.ry : 0.0f;
    const float rx = radius * viddef.rx;
    const float ry = radius * viddef.ry;
    const float lw = std::max(1.0f, thickness);
    const uint32_t rgba = pack_rgba(c[0], c[1], c[2], c[3]);
    static std::vector<::r_ui_vertex_t> verts;
    static std::vector<uint32_t> idx;
    verts.clear();
    idx.clear();
    const int segs = 32;
    verts.reserve((size_t)segs * 4u);
    idx.reserve((size_t)segs * 6u);
    float prev_x = cx + rx;
    float prev_y = cy;
    for (int i = 1; i <= segs; ++i) {
        float a1 = (float)i * (2.0f * (float)M_PI / (float)segs);
        float nx = cx + cosf(a1) * rx;
        float ny = cy + sinf(a1) * ry;
        append_pixel_segment(verts, idx, prev_x, prev_y, nx, ny, lw, rgba);
        prev_x = nx;
        prev_y = ny;
    }
    if (!idx.empty()) {
        ::R_UI_DrawGeometry(verts.data(), (uint32_t)verts.size(), idx.data(), (uint32_t)idx.size(),
                            0.0f, 0.0f, has_non_identity_mat() ? active_mat4() : nullptr,
                            (::qhandle_t)g_white_tex, ::R_UI_BLEND_ALPHA, active_scissor());
    }
}

/* =========================================================================
 * 3D Alias Model Submission (MD2 + .tag / MD3 / OBJ) via R_Mesh3D
 * ========================================================================= */

static void draw_alias_mesh_m3d(const model_t* mod, const mAliasMesh_t* mesh,
                                int frame, int oldframe, float backlerp,
                                int skin_idx, const Mat4& model_mat,
                                uint32_t flags, const float color[4]) {
    if (!mod || !mesh || mesh->num_verts <= 0 || mesh->num_tris <= 0 || !mesh->indexes)
        return;

    const int max_frames = std::max(1, mod->alias.num_frames);
    if (frame < 0 || frame >= max_frames) frame = 0;
    if (oldframe < 0 || oldframe >= max_frames) oldframe = frame;
    const float frontlerp = 1.0f - backlerp;

    uint32_t tex = g_white_tex;
    if (mesh->num_skins > 0 && mesh->skins) {
        int s = (skin_idx >= 0 && skin_idx < mesh->num_skins) ? skin_idx : 0;
        if (mesh->skins[s].skin && mesh->skins[s].skin->texnum)
            tex = mesh->skins[s].skin->texnum;
    }

    static std::vector<::r_mesh3d_vertex_t> verts;
    static std::vector<uint32_t> indices;
    verts.resize((size_t)mesh->num_verts);

    const mAliasVertex_t* v_cur = mesh->vertexes ? (mesh->vertexes + (size_t)frame * (size_t)mesh->num_verts) : nullptr;
    const mAliasVertex_t* v_old = mesh->vertexes ? (mesh->vertexes + (size_t)oldframe * (size_t)mesh->num_verts) : nullptr;
    vec3_t frame_trans = { 0.0f, 0.0f, 0.0f };
    if (mod->alias.frames && mod->alias.num_frames > 0) {
        const mAliasFrame_t& f_cur = mod->alias.frames[frame];
        const mAliasFrame_t& f_old = mod->alias.frames[oldframe];
        if (frame == oldframe || backlerp <= 0.001f) {
            VectorCopy(f_cur.translate, frame_trans);
        } else {
            for (int k = 0; k < 3; ++k) {
                frame_trans[k] = f_cur.translate[k] * frontlerp + f_old.translate[k] * backlerp;
            }
        }
    }

    for (int i = 0; i < mesh->num_verts; ++i) {
        ::r_mesh3d_vertex_t& dst = verts[(size_t)i];
        if (v_cur && v_old) {
            if (frame == oldframe || backlerp <= 0.001f) {
                dst.pos[0] = v_cur[i].point[0] + frame_trans[0];
                dst.pos[1] = v_cur[i].point[1] + frame_trans[1];
                dst.pos[2] = v_cur[i].point[2] + frame_trans[2];
                dst.normal[0] = v_cur[i].normal[0];
                dst.normal[1] = v_cur[i].normal[1];
                dst.normal[2] = v_cur[i].normal[2];
            } else {
                for (int k = 0; k < 3; ++k) {
                    dst.pos[k] = frame_trans[k] + v_cur[i].point[k] * frontlerp + v_old[i].point[k] * backlerp;
                    dst.normal[k] = v_cur[i].normal[k] * frontlerp + v_old[i].normal[k] * backlerp;
                }
            }
        } else if (mesh->verts) {
            dst.pos[0] = mesh->verts[i * 3 + 0];
            dst.pos[1] = mesh->verts[i * 3 + 1];
            dst.pos[2] = mesh->verts[i * 3 + 2];
            if (mesh->normals) {
                dst.normal[0] = mesh->normals[i * 3 + 0];
                dst.normal[1] = mesh->normals[i * 3 + 1];
                dst.normal[2] = mesh->normals[i * 3 + 2];
            } else {
                dst.normal[0] = 0.0f; dst.normal[1] = 0.0f; dst.normal[2] = 1.0f;
            }
        }
        if (mesh->stcoords) {
            dst.uv[0] = mesh->stcoords[i][0];
            dst.uv[1] = mesh->stcoords[i][1];
        } else if (mesh->texcoords) {
            dst.uv[0] = mesh->texcoords[i * 2 + 0];
            dst.uv[1] = mesh->texcoords[i * 2 + 1];
        } else {
            dst.uv[0] = dst.uv[1] = 0.0f;
        }
        dst.lm_uv[0] = dst.lm_uv[1] = 0.0f;
        dst.rgba = 0xFFFFFFFFu;
    }

    const int n_idx = mesh->num_tris * 3;
    indices.resize((size_t)n_idx);
    for (int i = 0; i < n_idx; ++i) {
        int id = mesh->indexes[i];
        indices[(size_t)i] = (id >= 0 && id < mesh->num_verts) ? (uint32_t)id : 0u;
    }

    ::R_Mesh3D_DrawImmediate(verts.data(), (uint32_t)verts.size(),
                             indices.data(), (uint32_t)indices.size(),
                             model_mat.m, (::qhandle_t)tex, (::qhandle_t)g_white_tex,
                             flags, color);
}

static bool compute_tag_mat(const model_t* mod, const char* tagname,
                            int frame, int oldframe, float backlerp, Mat4& out) {
    if (!mod || !tagname) return false;
    const mAliasTagOrientation_t* current = nullptr;
    const mAliasTagOrientation_t* old = nullptr;
    R_GetTags(mod, tagname, frame, oldframe, &current, &old);
    if (!current || !old) return false;
    R_InterpolateTransform(backlerp, mod->alias.num_frames, current, old, out.m);
    return true;
}

static void apply_transform_model_direct(Mat4& m, const modelInfo_t* mi) {
    if (!mi) return;
    if (mi->origin) {
        m = mat4_mul(m, mat4_translate(mi->origin[0], mi->origin[1], mi->origin[2]));
    }
    if (mi->angles) {
        if (mi->angles[0] != 0.0f) m = mat4_mul(m, mat4_rotate(mi->angles[0], 0, 0, 1));
        if (mi->angles[1] != 0.0f) m = mat4_mul(m, mat4_rotate(mi->angles[1], 0, 1, 0));
        if (mi->angles[2] != 0.0f) m = mat4_mul(m, mat4_rotate(mi->angles[2], 1, 0, 0));
    }
    if (mi->scale) {
        m = mat4_mul(m, mat4_scale(mi->scale[0], mi->scale[1], mi->scale[2]));
    }
    if (mi->center) {
        m = mat4_mul(m, mat4_translate(mi->center[0], mi->center[1], mi->center[2]));
    }
}

void R_DrawAliasModel(entity_t* e) {
    if (!e || !e->model) return;
    const model_t* mod = e->model;
    if (mod->type != mod_alias_md2 && mod->type != mod_alias_md3 && mod->type != mod_obj)
        return;
    if (mod->alias.num_meshes <= 0)
        return;

    Mat4 model_mat;
    memcpy(model_mat.m, e->transform.matrix, sizeof(model_mat.m));
    if (e->scale[0] != 0.0f || e->scale[1] != 0.0f || e->scale[2] != 0.0f) {
        float sx = e->scale[0] != 0.0f ? e->scale[0] : 1.0f;
        float sy = e->scale[1] != 0.0f ? e->scale[1] : 1.0f;
        float sz = e->scale[2] != 0.0f ? e->scale[2] : 1.0f;
        model_mat = mat4_mul(model_mat, mat4_scale(sx, sy, sz));
    }

    float col[4] = { 1.0f, 1.0f, 1.0f, (e->alpha > 0.0f && e->alpha < 1.0f) ? e->alpha : 1.0f };

    uint32_t flags = R_M3D_DEPTH_TEST | R_M3D_LIT;
    if (col[3] < 0.99f || (e->flags & RF_TRANSLUCENT)) {
        flags |= R_M3D_BLEND_ALPHA;
    } else {
        flags |= R_M3D_DEPTH_WRITE;
    }

    for (int m_idx = 0; m_idx < mod->alias.num_meshes; ++m_idx) {
        draw_alias_mesh_m3d(mod, &mod->alias.meshes[m_idx],
                            e->as.frame, e->as.oldframe, e->as.backlerp,
                            e->skinnum, model_mat, flags, col);
    }
    refdef.aliasCount++;
}

static bool g_in_2d_3d_view = false;
static Mat4 g_ui_model_extra = {{ 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 }};

void R_DrawModelDirect(modelInfo_t* mi, modelInfo_t* pmi, const char* tagname) {
    if (!mi) return;
    if (!mi->model && Q_strvalid(mi->name)) {
        mi->model = R_FindModel(mi->name);
    }
    if (!mi->model) return;
    const model_t* mod = mi->model;
    if (mod->type != mod_alias_md2 && mod->type != mod_alias_md3 && mod->type != mod_obj)
        return;
    if (mod->alias.num_meshes <= 0)
        return;

    R_AliasModelState(mod, &mi->mesh, &mi->frame, &mi->oldframe, &mi->skin);

    const int w = (int)viddef.context.width;
    const int h = (int)viddef.context.height;
    if (w <= 0 || h <= 0) return;

    ::r_mesh3d_view_t v;
    memset(&v, 0, sizeof(v));
    v.x = 0; v.y = 0; v.width = w; v.height = h;
    if (const clipRect_t* sc = active_scissor()) {
        v.enable_scissor = true;
        v.scissor_px = *sc;
    }
    v.clear_depth = (!g_in_2d_3d_view && pmi == nullptr);
    Mat4 proj = mat4_ortho(0.0f, (float)w, (float)h, 0.0f, -9999.0f, 9999.0f);
    Mat4 view = mat4_identity();
    memcpy(v.proj_matrix, proj.m, sizeof(proj.m));
    memcpy(v.view_matrix, view.m, sizeof(view.m));
    v.light_dir[0] = 0.3f; v.light_dir[1] = -0.4f; v.light_dir[2] = 0.85f;
    v.ambient_rgb[0] = v.ambient_rgb[1] = v.ambient_rgb[2] = 0.50f;
    v.diffuse_rgb[0] = v.diffuse_rgb[1] = v.diffuse_rgb[2] = 0.80f;

    Mat4 m = g_in_2d_3d_view ? g_ui_model_extra : (g_mat_stack.empty() ? mat4_identity() : g_mat_stack.back());
    if (!g_in_2d_3d_view) {
        m = mat4_mul(m, mat4_scale(viddef.rx, viddef.ry, (viddef.rx + viddef.ry) * 0.5f));
    }

    if (pmi) {
        if (!pmi->model && Q_strvalid(pmi->name)) {
            pmi->model = R_FindModel(pmi->name);
        }
        if (pmi->model) {
            R_AliasModelState(pmi->model, &pmi->mesh, &pmi->frame, &pmi->oldframe, &pmi->skin);
            apply_transform_model_direct(m, pmi);
            if (tagname) {
                Mat4 tm;
                if (compute_tag_mat(pmi->model, tagname, pmi->frame, pmi->oldframe, pmi->backlerp, tm)) {
                    m = mat4_mul(m, tm);
                }
            }
        }
    }

    apply_transform_model_direct(m, mi);

    float col[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    if (mi->color) memcpy(col, mi->color, sizeof(col));

    const bool started_here = !g_in_2d_3d_view;
    if (started_here) ::R_Mesh3D_BeginView(&v);

    if (mi->mesh > 0 && mi->mesh < mod->alias.num_meshes) {
        draw_alias_mesh_m3d(mod, &mod->alias.meshes[mi->mesh],
                            mi->frame, mi->oldframe, mi->backlerp,
                            mi->skin, m, R_M3D_DEPTH_TEST | R_M3D_DEPTH_WRITE | R_M3D_LIT, col);
    } else {
        for (int m_idx = 0; m_idx < mod->alias.num_meshes; ++m_idx) {
            draw_alias_mesh_m3d(mod, &mod->alias.meshes[m_idx],
                                mi->frame, mi->oldframe, mi->backlerp,
                                mi->skin, m, R_M3D_DEPTH_TEST | R_M3D_DEPTH_WRITE | R_M3D_LIT, col);
        }
    }

    if (started_here) ::R_Mesh3D_EndView();
}

void R_DrawModelParticle(modelInfo_t* mi) {
    if (!mi || !mi->model || mi->model->alias.num_meshes <= 0) return;
    Mat4 m = mat4_identity();
    if (mi->origin) m = mat4_mul(m, mat4_translate(mi->origin[0], mi->origin[1], mi->origin[2]));
    if (mi->angles) {
        if (mi->angles[YAW]   != 0.0f) m = mat4_mul(m, mat4_rotate(mi->angles[YAW],    0, 0, 1));
        if (mi->angles[PITCH] != 0.0f) m = mat4_mul(m, mat4_rotate(mi->angles[PITCH],  0, 1, 0));
        if (mi->angles[ROLL]  != 0.0f) m = mat4_mul(m, mat4_rotate(-mi->angles[ROLL],  1, 0, 0));
    }
    if (mi->scale) m = mat4_mul(m, mat4_scale(mi->scale[0], mi->scale[1], mi->scale[2]));
    float col[4] = { 1, 1, 1, 1 };
    if (mi->color) memcpy(col, mi->color, sizeof(col));
    for (int m_idx = 0; m_idx < mi->model->alias.num_meshes; ++m_idx) {
        draw_alias_mesh_m3d(mi->model, &mi->model->alias.meshes[m_idx],
                            mi->frame, mi->oldframe, mi->backlerp,
                            mi->skin, m, R_M3D_DEPTH_TEST | R_M3D_DEPTH_WRITE | R_M3D_LIT, col);
    }
}

/* =========================================================================
 * Multi-Tile BSP v78 Rendering with 8-Level Slicing & Day/Night Lightmaps
 * ========================================================================= */

struct BspRenderRef {
    const mBspModel_t* bsp;
    vec3_t origin;
    vec3_t angles;
};
static std::vector<BspRenderRef> g_bsp_rrefs;

void R_ClearBspRRefs(void) { g_bsp_rrefs.clear(); }

void R_AddBspRRef(const mBspModel_t* model, const vec3_t origin, const vec3_t angles, const bool forceVisibility) {
    if (!model) return;
    BspRenderRef rr;
    rr.bsp = model;
    VectorCopy(origin, rr.origin);
    VectorCopy(angles, rr.angles);
    g_bsp_rrefs.push_back(rr);

    if (forceVisibility) {
        mBspSurface_t* surf = &model->surfaces[model->firstmodelsurface];
        for (int i = 0; i < model->nummodelsurfaces; ++i, ++surf) {
            surf->frame = r_locals.frame;
        }
    }
}

static void mark_bsp_node_recursive(const mBspNode_t* node, int tile) {
    if (!node) return;
    if (node->contents == CONTENTS_PATHFINDING_NODE) {
        mark_bsp_node_recursive(node->children[0], tile);
        mark_bsp_node_recursive(node->children[1], tile);
        return;
    }
    if (node->contents > CONTENTS_NODE) return;

    mBspSurface_t* surf = r_mapTiles[tile]->bsp.surfaces + node->firstsurface;
    for (int i = 0; i < node->numsurfaces; ++i, ++surf) {
        surf->frame = r_locals.frame;
    }
    mark_bsp_node_recursive(node->children[0], tile);
    mark_bsp_node_recursive(node->children[1], tile);
}

void R_GetLevelSurfaceLists(void) {
    if (r_drawworld && !r_drawworld->integer) return;
    const int mask = 1 << refdef.worldlevel;
    for (int tile = 0; tile < r_numMapTiles; ++tile) {
        if (!r_mapTiles[tile]) continue;
        mBspModel_t* bsp = &r_mapTiles[tile]->bsp;
        for (int i = 0; i <= LEVEL_LASTVISIBLE && i < bsp->numsubmodels; ++i) {
            if (i && !(i & mask)) continue;
            mBspHeader_t* hdr = &bsp->submodels[i];
            if (!hdr->numfaces || hdr->headnode < 0 || hdr->headnode >= bsp->numnodes) continue;
            mark_bsp_node_recursive(bsp->nodes + hdr->headnode, tile);
        }
    }
}

static void draw_bsp_surface_pass(const mBspModel_t* bsp, const Mat4& model_mat, int pass_kind) {
    /* pass_kind: 0 = opaque, 1 = alphatest, 2 = blend */
    if (!bsp) return;
    const mBspModel_t* tile = (bsp->maptile >= 0 && bsp->maptile < r_numMapTiles && r_mapTiles[bsp->maptile])
        ? &r_mapTiles[bsp->maptile]->bsp : bsp;
    if (!tile || !tile->verts || !tile->texcoords || !tile->surfaces) return;
    const bool is_submodel = (bsp != tile);

    static std::vector<::r_mesh3d_vertex_t> batch_verts;
    static std::vector<uint32_t> batch_idx;

    int start = is_submodel ? bsp->firstmodelsurface : 0;
    int count = is_submodel ? bsp->nummodelsurfaces : tile->numsurfaces;
    if (start < 0) start = 0;
    if (start + count > tile->numsurfaces) count = tile->numsurfaces - start;

    uint32_t cur_tex = 0;
    uint32_t cur_lm = 0;
    float cur_alpha = 1.0f;

    auto flush = [&]() {
        if (batch_idx.empty()) return;
        uint32_t flags = R_M3D_DEPTH_TEST | R_M3D_CULL_BACK;
        if (pass_kind == 0) {
            flags |= R_M3D_DEPTH_WRITE;
        } else if (pass_kind == 1) {
            flags |= R_M3D_DEPTH_WRITE | R_M3D_ALPHA_TEST;
        } else {
            flags |= R_M3D_BLEND_ALPHA;
        }
        if (cur_lm) {
            flags |= R_M3D_LIGHTMAP | R_M3D_DOUBLE_LIGHT;
        } else {
            flags |= R_M3D_LIT;
        }
        float col[4] = { 1.0f, 1.0f, 1.0f, cur_alpha };
        ::R_Mesh3D_DrawImmediate(batch_verts.data(), (uint32_t)batch_verts.size(),
                                 batch_idx.data(), (uint32_t)batch_idx.size(),
                                 model_mat.m, (::qhandle_t)(cur_tex ? cur_tex : g_white_tex),
                                 (::qhandle_t)(cur_lm ? cur_lm : g_white_tex),
                                 flags, col);
        batch_verts.clear();
        batch_idx.clear();
        refdef.batchCount++;
    };

    for (int i = 0; i < count; ++i) {
        const mBspSurface_t* surf = &tile->surfaces[start + i];
        if (!is_submodel && surf->frame != r_locals.frame) continue;
        if (!surf->texinfo || (surf->texinfo->flags & SURF_NODRAW)) continue;
        if (surf->numedges < 3) continue;

        const uint32_t sf = surf->texinfo->flags;
        const bool is_blend = (sf & (SURF_BLEND33 | SURF_BLEND66)) != 0 ||
                              (surf->texinfo->image && surf->texinfo->image->has_alpha && !(sf & SURF_ALPHATEST));
        const bool is_atest = (sf & SURF_ALPHATEST) != 0;

        int kind = is_blend ? 2 : (is_atest ? 1 : 0);
        if (kind != pass_kind) continue;

        uint32_t tex = (surf->texinfo->image && surf->texinfo->image->texnum)
            ? surf->texinfo->image->texnum : g_white_tex;
        uint32_t lm = (surf->lightmap_texnum > 0) ? (uint32_t)surf->lightmap_texnum : 0u;
        float alpha = (sf & SURF_BLEND33) ? 0.33f : ((sf & SURF_BLEND66) ? 0.66f : 1.0f);

        if (!batch_idx.empty() &&
            (tex != cur_tex || lm != cur_lm || fabsf(alpha - cur_alpha) > 0.01f || batch_verts.size() > 16000)) {
            flush();
        }
        cur_tex = tex;
        cur_lm = lm;
        cur_alpha = alpha;

        const uint32_t base_v = (uint32_t)batch_verts.size();
        for (int e = 0; e < surf->numedges; ++e) {
            const unsigned int vi = surf->index + (unsigned int)e;
            ::r_mesh3d_vertex_t v;
            v.pos[0] = tile->verts[vi * 3 + 0];
            v.pos[1] = tile->verts[vi * 3 + 1];
            v.pos[2] = tile->verts[vi * 3 + 2];
            if (tile->normals) {
                v.normal[0] = tile->normals[vi * 3 + 0];
                v.normal[1] = tile->normals[vi * 3 + 1];
                v.normal[2] = tile->normals[vi * 3 + 2];
            } else {
                v.normal[0] = surf->normal[0];
                v.normal[1] = surf->normal[1];
                v.normal[2] = surf->normal[2];
            }
            v.uv[0] = tile->texcoords[vi * 2 + 0];
            v.uv[1] = tile->texcoords[vi * 2 + 1];
            if (tile->lmtexcoords && lm) {
                v.lm_uv[0] = tile->lmtexcoords[vi * 2 + 0];
                v.lm_uv[1] = tile->lmtexcoords[vi * 2 + 1];
            } else {
                v.lm_uv[0] = v.lm_uv[1] = 0.0f;
            }
            v.rgba = 0xFFFFFFFFu;
            batch_verts.push_back(v);
        }
        /* Triangle fan from base_v */
        for (int e = 1; e < surf->numedges - 1; ++e) {
            batch_idx.push_back(base_v);
            batch_idx.push_back(base_v + (uint32_t)e);
            batch_idx.push_back(base_v + (uint32_t)(e + 1));
        }
        refdef.brushCount++;
    }
    flush();
}

void R_RenderOpaqueBspRRefs(void) {
    for (const auto& rr : g_bsp_rrefs) {
        Mat4 m = mat4_translate(rr.origin[0], rr.origin[1], rr.origin[2]);
        if (rr.angles[YAW]   != 0.0f) m = mat4_mul(m, mat4_rotate(rr.angles[YAW],   0, 0, 1));
        if (rr.angles[PITCH] != 0.0f) m = mat4_mul(m, mat4_rotate(rr.angles[PITCH], 0, 1, 0));
        if (rr.angles[ROLL]  != 0.0f) m = mat4_mul(m, mat4_rotate(rr.angles[ROLL],  1, 0, 0));
        draw_bsp_surface_pass(rr.bsp, m, 0);
    }
}
void R_RenderOpaqueWarpBspRRefs(void) {}
void R_RenderAlphaTestBspRRefs(void) {
    for (const auto& rr : g_bsp_rrefs) {
        Mat4 m = mat4_translate(rr.origin[0], rr.origin[1], rr.origin[2]);
        if (rr.angles[YAW]   != 0.0f) m = mat4_mul(m, mat4_rotate(rr.angles[YAW],   0, 0, 1));
        if (rr.angles[PITCH] != 0.0f) m = mat4_mul(m, mat4_rotate(rr.angles[PITCH], 0, 1, 0));
        if (rr.angles[ROLL]  != 0.0f) m = mat4_mul(m, mat4_rotate(rr.angles[ROLL],  1, 0, 0));
        draw_bsp_surface_pass(rr.bsp, m, 1);
    }
}
void R_RenderMaterialBspRRefs(void) {}
void R_RenderFlareBspRRefs(void) {}
void R_RenderBlendBspRRefs(void) {
    for (const auto& rr : g_bsp_rrefs) {
        Mat4 m = mat4_translate(rr.origin[0], rr.origin[1], rr.origin[2]);
        if (rr.angles[YAW]   != 0.0f) m = mat4_mul(m, mat4_rotate(rr.angles[YAW],   0, 0, 1));
        if (rr.angles[PITCH] != 0.0f) m = mat4_mul(m, mat4_rotate(rr.angles[PITCH], 0, 1, 0));
        if (rr.angles[ROLL]  != 0.0f) m = mat4_mul(m, mat4_rotate(rr.angles[ROLL],  1, 0, 0));
        draw_bsp_surface_pass(rr.bsp, m, 2);
    }
}
void R_RenderBlendWarpBspRRefs(void) {}

/* =========================================================================
 * 3D Particles, Coronas, Surface Flares, Bounding Boxes
 * ========================================================================= */

struct UfoSurfaceFlare {
    vec3_t origin;
    vec3_t normal;
    vec3_t color;
    float  radius;
    int    tile;
};
static std::vector<UfoSurfaceFlare> g_surface_flares;

static void clear_surface_flares_list() {
    g_surface_flares.clear();
}

static uint32_t ufo_pack_rgba(const float c[4]) {
    auto to_u8 = [](float f) -> uint32_t {
        if (f <= 0.0f) return 0u;
        if (f >= 1.0f) return 255u;
        return (uint32_t)(f * 255.0f + 0.5f);
    };
    return to_u8(c[0]) | (to_u8(c[1]) << 8u) | (to_u8(c[2]) << 16u) | (to_u8(c[3]) << 24u);
}

enum {
    UFO_PTL_CLASS_TACTICAL_UI = 1u << 0,
    UFO_PTL_CLASS_BLOOD       = 1u << 1,
};

static uint8_t ufo_classify_ptl_def(const ptlDef_t* ctrl) {
    if (!ctrl || !ctrl->name[0]) return 0u;
    struct CacheEntry {
        const ptlDef_t* ctrl;
        uint8_t         flags;
    };
    static CacheEntry cache[64];
    uintptr_t h = (uintptr_t)ctrl;
    size_t slot = ((h >> 4) ^ (h >> 11)) & 63u;
    if (cache[slot].ctrl == ctrl)
        return cache[slot].flags;

    const char* n = ctrl->name;
    uint8_t flags = 0u;
    if (strstr(n, "cross") != nullptr ||
        strstr(n, "blocked") != nullptr ||
        strstr(n, "Tracer") != nullptr ||
        strstr(n, "tracer") != nullptr ||
        strstr(n, "cursor") != nullptr ||
        strstr(n, "circle") != nullptr ||
        strstr(n, "rescue") != nullptr ||
        strstr(n, "move") != nullptr ||
        strstr(n, "select") != nullptr) {
        flags |= UFO_PTL_CLASS_TACTICAL_UI;
    }
    if (strstr(n, "blood") != nullptr || strstr(n, "Blood") != nullptr) {
        flags |= UFO_PTL_CLASS_BLOOD;
    }
    cache[slot].ctrl = ctrl;
    cache[slot].flags = flags;
    return flags;
}

void R_DrawParticles(void) {
    if (r_particles && !r_particles->integer) return;
    const bool efx_on = ::R_EnhancedFX_IsEnabled();
    const bool gore_ok = !efx_on || ::R_EnhancedFX_GoreEnabled();
    const float max_z = (float)(refdef.worldlevel + 1) * (float)UNIT_HEIGHT;

    struct SortItem {
        int     idx;
        float   dist2;
        uint8_t pclass;
    };
    static std::vector<SortItem> order;
    order.clear();
    order.reserve((size_t)std::max(r_numParticles, 0));

    for (int i = 0; i < r_numParticles; ++i) {
        const ptl_t* p = &r_particleArray[i];
        if (!p->inuse || p->invis) continue;
        if (p->levelFlags && !(p->levelFlags & (1 << refdef.worldlevel))) continue;
        vec3_t pos;
        VectorAdd(p->s, p->offset, pos);
        if (p->autohide && pos[2] > max_z) continue;
        const uint8_t pclass = ufo_classify_ptl_def(p->ctrl);
        if (!gore_ok && (pclass & UFO_PTL_CLASS_BLOOD)) continue;

        if (p->model && p->model->art.model) {
            modelInfo_t mi;
            OBJZERO(mi);
            mi.model = p->model->art.model;
            mi.origin = pos;
            mi.angles = const_cast<float*>(p->angles);
            mi.scale = const_cast<float*>(p->scale);
            mi.skin = p->skin;
            mi.frame = p->frame;
            mi.color = const_cast<float*>(p->color);
            R_DrawModelParticle(&mi);
            continue;
        }

        if (p->style != STYLE_LINE) {
            if (!p->pic || !p->pic->art.image || !p->pic->art.image->texnum)
                continue;
            if (p->size[0] <= 0.01f && p->size[1] <= 0.01f)
                continue;
        }

        vec3_t diff;
        VectorSubtract(pos, refdef.viewOrigin, diff);
        order.push_back({ i, DotProduct(diff, diff), pclass });
    }

    if (order.empty()) return;

    /* Back-to-front depth sort for clean translucent layering */
    std::sort(order.begin(), order.end(), [](const SortItem& a, const SortItem& b) {
        return a.dist2 > b.dist2;
    });

    Mat4 id = mat4_identity();
    static const float white4[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    static std::vector<::r_mesh3d_vertex_t> batch_verts;
    static std::vector<uint32_t> batch_idx;
    batch_verts.clear();
    batch_idx.clear();

    uint32_t cur_tex = 0;
    uint32_t cur_flags = 0;

    auto flush = [&]() {
        if (batch_idx.empty()) return;
        ::R_Mesh3D_DrawImmediate(batch_verts.data(), (uint32_t)batch_verts.size(),
                                 batch_idx.data(), (uint32_t)batch_idx.size(),
                                 id.m, (::qhandle_t)(cur_tex ? cur_tex : g_white_tex),
                                 (::qhandle_t)g_white_tex, cur_flags, white4);
        batch_verts.clear();
        batch_idx.clear();
        refdef.batchCount++;
    };

    for (const auto& item : order) {
        const ptl_t* p = &r_particleArray[item.idx];
        uint32_t tex = (p->pic && p->pic->art.image && p->pic->art.image->texnum)
            ? p->pic->art.image->texnum : g_white_tex;

        uint32_t flags = R_M3D_DEPTH_TEST;
        if (p->style == STYLE_LINE)
            flags |= R_M3D_LINES;
        if (p->blend == BLEND_ADD || p->blend == BLEND_ONE)
            flags |= R_M3D_BLEND_ADD;
        else if (p->blend == BLEND_FILTER || p->blend == BLEND_INVFILTER)
            flags |= R_M3D_BLEND_FILTER;
        else if (p->blend == BLEND_REPLACE)
            flags |= R_M3D_ALPHA_TEST | R_M3D_DEPTH_WRITE;
        else
            flags |= R_M3D_BLEND_ALPHA;

        /* Apply world/local offset when provided */
        vec3_t pos;
        VectorAdd(p->s, p->offset, pos);

        /* Non-destructive Enhanced FX glow corona for bright combat weapons/plasma/explosions */
        if (efx_on && (p->blend == BLEND_ADD || p->blend == BLEND_ONE) &&
            !(item.pclass & UFO_PTL_CLASS_TACTICAL_UI)) {
            float lum = p->color[0] * 0.30f + p->color[1] * 0.59f + p->color[2] * 0.11f;
            float alpha = p->color[3];
            if (lum * alpha > 0.35f && (p->lightIntensity > 0.0f || p->size[0] >= 12.0f)) {
                vec3_t ccol = { p->color[0] * alpha * 0.45f,
                                p->color[1] * alpha * 0.45f,
                                p->color[2] * alpha * 0.45f };
                float crad = std::min(std::max(p->size[0] * 1.4f, 14.0f), 96.0f);
                R_AddCorona(pos, crad, ccol);
            }
        }

        if (!batch_idx.empty() && (tex != cur_tex || flags != cur_flags || batch_verts.size() > 16000)) {
            flush();
        }
        cur_tex = tex;
        cur_flags = flags;

        const uint32_t packed_rgba = ufo_pack_rgba(p->color);
        const float u0 = p->scrollS * p->t;
        const float v0 = p->scrollT * p->t;
        const float sx = p->size[0] > 0.01f ? p->size[0] : p->size[1];
        const float sy = p->size[1] > 0.01f ? p->size[1] : sx;
        const float hw = sx * 0.5f;
        const float hh = sy * 0.5f;

        if (p->style == STYLE_LINE) {
            uint32_t base_v = (uint32_t)batch_verts.size();
            ::r_mesh3d_vertex_t lv[2];
            memset(lv, 0, sizeof(lv));
            VectorCopy(p->origin, lv[0].pos);
            VectorCopy(pos, lv[1].pos);
            lv[0].normal[2] = lv[1].normal[2] = 1.0f;
            lv[0].rgba = lv[1].rgba = packed_rgba;
            batch_verts.push_back(lv[0]);
            batch_verts.push_back(lv[1]);
            batch_idx.push_back(base_v);
            batch_idx.push_back(base_v + 1u);
            continue;
        }

        vec3_t qpos[4];
        float u1 = u0 + 1.0f;
        float v1 = v0 + 1.0f;

        if (p->style == STYLE_BEAM) {
            /* Camera-oriented ribbon spanning p->origin -> pos */
            vec3_t seg, mid, to_eye, side;
            VectorSubtract(pos, p->origin, seg);
            float seg_len2 = DotProduct(seg, seg);
            if (seg_len2 < 1e-4f) continue;
            float seg_len = sqrtf(seg_len2);
            VectorScale(seg, 1.0f / seg_len, seg);
            for (int k = 0; k < 3; ++k) mid[k] = 0.5f * (p->origin[k] + pos[k]);
            VectorSubtract(refdef.viewOrigin, mid, to_eye);
            CrossProduct(seg, to_eye, side);
            float side_len2 = DotProduct(side, side);
            if (side_len2 < 1e-8f)
                VectorScale(r_locals.right, hw, side);
            else
                VectorScale(side, hw / sqrtf(side_len2), side);

            for (int k = 0; k < 3; ++k) {
                qpos[0][k] = p->origin[k] - side[k];
                qpos[1][k] = pos[k] - side[k];
                qpos[2][k] = pos[k] + side[k];
                qpos[3][k] = p->origin[k] + side[k];
            }
            if (p->size[1] > 1.0f) {
                u1 = u0 + std::max(1.0f, seg_len / p->size[1]);
            }
        } else if (p->style == STYLE_AXIS) {
            /* Velocity- or angle-aligned stretched ribbon */
            vec3_t axis;
            float v_len2 = DotProduct(p->v, p->v);
            if (v_len2 > 0.01f) {
                VectorScale(p->v, 1.0f / sqrtf(v_len2), axis);
            } else {
                AngleVectors(p->angles, axis, nullptr, nullptr);
                float a_len2 = DotProduct(axis, axis);
                if (a_len2 < 1e-8f)
                    VectorSet(axis, 0.0f, 0.0f, 1.0f);
                else if (fabsf(a_len2 - 1.0f) > 1e-3f)
                    VectorScale(axis, 1.0f / sqrtf(a_len2), axis);
            }
            vec3_t to_eye, side, along;
            VectorSubtract(refdef.viewOrigin, pos, to_eye);
            CrossProduct(axis, to_eye, side);
            float side_len2 = DotProduct(side, side);
            if (side_len2 < 1e-8f)
                VectorScale(r_locals.right, hw, side);
            else
                VectorScale(side, hw / sqrtf(side_len2), side);
            VectorScale(axis, hh, along);
            for (int k = 0; k < 3; ++k) {
                qpos[0][k] = pos[k] - side[k] + along[k];
                qpos[1][k] = pos[k] + side[k] + along[k];
                qpos[2][k] = pos[k] + side[k] - along[k];
                qpos[3][k] = pos[k] - side[k] - along[k];
            }
        } else if (p->style == STYLE_ROTATED) {
            /* World-oriented quad driven by p->angles */
            vec3_t fwd, right, up;
            AngleVectors(p->angles, fwd, right, up);
            VectorScale(right, hw, right);
            VectorScale(up, hh, up);
            for (int k = 0; k < 3; ++k) {
                qpos[0][k] = pos[k] - right[k] + up[k];
                qpos[1][k] = pos[k] + right[k] + up[k];
                qpos[2][k] = pos[k] + right[k] - up[k];
                qpos[3][k] = pos[k] - right[k] - up[k];
            }
        } else if (p->style == STYLE_CIRCLE) {
            /* Ground-aligned XY tactical disc / shockwave ring */
            float yaw = p->angles[YAW] * (float)(M_PI / 180.0);
            float cy = cosf(yaw), sy = sinf(yaw);
            vec3_t right = { cy * hw, sy * hw, 0.0f };
            vec3_t up    = { -sy * hh, cy * hh, 0.0f };
            for (int k = 0; k < 3; ++k) {
                qpos[0][k] = pos[k] - right[k] + up[k];
                qpos[1][k] = pos[k] + right[k] + up[k];
                qpos[2][k] = pos[k] + right[k] - up[k];
                qpos[3][k] = pos[k] - right[k] - up[k];
            }
        } else {
            /* STYLE_FACING: camera-facing billboard with optional roll spin */
            vec3_t r, u;
            if (fabsf(p->angles[ROLL]) > 0.01f) {
                float rad = p->angles[ROLL] * (float)(M_PI / 180.0);
                float cr = cosf(rad), sr = sinf(rad);
                for (int k = 0; k < 3; ++k) {
                    r[k] = (r_locals.right[k] * cr + r_locals.up[k] * sr) * hw;
                    u[k] = (-r_locals.right[k] * sr + r_locals.up[k] * cr) * hh;
                }
            } else {
                VectorScale(r_locals.right, hw, r);
                VectorScale(r_locals.up, hh, u);
            }
            for (int k = 0; k < 3; ++k) {
                qpos[0][k] = pos[k] - r[k] + u[k];
                qpos[1][k] = pos[k] + r[k] + u[k];
                qpos[2][k] = pos[k] + r[k] - u[k];
                qpos[3][k] = pos[k] - r[k] - u[k];
            }
        }

        uint32_t base_v = (uint32_t)batch_verts.size();
        ::r_mesh3d_vertex_t v[4];
        memset(v, 0, sizeof(v));
        for (int k = 0; k < 4; ++k) {
            VectorCopy(qpos[k], v[k].pos);
            v[k].normal[2] = 1.0f;
            v[k].rgba = packed_rgba;
        }
        v[0].uv[0] = u0; v[0].uv[1] = v0;
        v[1].uv[0] = u1; v[1].uv[1] = v0;
        v[2].uv[0] = u1; v[2].uv[1] = v1;
        v[3].uv[0] = u0; v[3].uv[1] = v1;

        for (int k = 0; k < 4; ++k) batch_verts.push_back(v[k]);
        batch_idx.push_back(base_v + 0u);
        batch_idx.push_back(base_v + 1u);
        batch_idx.push_back(base_v + 2u);
        batch_idx.push_back(base_v + 0u);
        batch_idx.push_back(base_v + 2u);
        batch_idx.push_back(base_v + 3u);
    }

    flush();
}

void R_AddCorona(const vec3_t org, float radius, const vec3_t color) {
    if (refdef.numCoronas >= MAX_CORONAS) return;
    corona_t* c = &refdef.coronas[refdef.numCoronas++];
    VectorCopy(org, c->org);
    c->radius = radius;
    VectorCopy(color, c->color);
}

void R_DrawCoronas(void) {
    if ((r_coronas && !r_coronas->integer) || refdef.numCoronas <= 0) return;
    image_t* img = get_corona_image();
    if (!img) return;
    static std::vector<::r_mesh3d_vertex_t> batch_verts;
    static std::vector<uint32_t> batch_idx;
    batch_verts.clear();
    batch_idx.clear();
    batch_verts.reserve((size_t)refdef.numCoronas * 4u);
    batch_idx.reserve((size_t)refdef.numCoronas * 6u);
    for (int i = 0; i < refdef.numCoronas; ++i) {
        const corona_t* c = &refdef.coronas[i];
        vec3_t r, u;
        VectorScale(r_locals.right, c->radius, r);
        VectorScale(r_locals.up, c->radius, u);
        float col[4] = { c->color[0], c->color[1], c->color[2], 0.7f };
        const uint32_t rgba = ufo_pack_rgba(col);
        const uint32_t base_v = (uint32_t)batch_verts.size();
        ::r_mesh3d_vertex_t v[4];
        memset(v, 0, sizeof(v));
        for (int k = 0; k < 3; ++k) {
            v[0].pos[k] = c->org[k] - r[k] + u[k];
            v[1].pos[k] = c->org[k] + r[k] + u[k];
            v[2].pos[k] = c->org[k] + r[k] - u[k];
            v[3].pos[k] = c->org[k] - r[k] - u[k];
        }
        v[0].uv[0] = 0.0f; v[0].uv[1] = 0.0f;
        v[1].uv[0] = 1.0f; v[1].uv[1] = 0.0f;
        v[2].uv[0] = 1.0f; v[2].uv[1] = 1.0f;
        v[3].uv[0] = 0.0f; v[3].uv[1] = 1.0f;
        for (int k = 0; k < 4; ++k) {
            v[k].normal[2] = 1.0f;
            v[k].rgba = rgba;
            batch_verts.push_back(v[k]);
        }
        batch_idx.push_back(base_v + 0u);
        batch_idx.push_back(base_v + 1u);
        batch_idx.push_back(base_v + 2u);
        batch_idx.push_back(base_v + 0u);
        batch_idx.push_back(base_v + 2u);
        batch_idx.push_back(base_v + 3u);
    }
    if (!batch_idx.empty()) {
        Mat4 id = mat4_identity();
        static const float white4[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        ::R_Mesh3D_DrawImmediate(batch_verts.data(), (uint32_t)batch_verts.size(),
                                 batch_idx.data(), (uint32_t)batch_idx.size(),
                                 id.m, (::qhandle_t)img->texnum, (::qhandle_t)g_white_tex,
                                 R_M3D_DEPTH_TEST | R_M3D_BLEND_ADD, white4);
        refdef.batchCount++;
    }
}

void R_CreateSurfaceFlare(mBspSurface_t* surf) {
    if (!surf || !surf->texinfo || !(surf->texinfo->flags & SURF_LIGHT))
        return;
    if (g_surface_flares.size() >= 256)
        return;

    UfoSurfaceFlare fl;
    VectorCopy(surf->center, fl.origin);
    VectorCopy(surf->normal, fl.normal);
    VectorMA(fl.origin, 2.0f, fl.normal, fl.origin);
    float r = std::max(0.25f, surf->lightColor[0]);
    float g = std::max(0.25f, surf->lightColor[1]);
    float b = std::max(0.25f, surf->lightColor[2]);
    VectorSet(fl.color, r, g, b);
    float ext = sqrtf(surf->stextents[0] * surf->stextents[0] + surf->stextents[1] * surf->stextents[1]);
    fl.radius = std::min(std::max(ext * 0.45f, 18.0f), 64.0f);
    fl.tile = surf->tile;
    g_surface_flares.push_back(fl);
}

void R_DrawFlares(void) {
    if ((r_flares && !r_flares->integer) || g_surface_flares.empty())
        return;
    image_t* img = get_corona_image();
    if (!img)
        return;

    const float max_z = (float)(refdef.worldlevel + 1) * (float)UNIT_HEIGHT;
    const float intensity = ::R_EnhancedFX_IsEnabled() ? 0.55f : 0.35f;
    static std::vector<::r_mesh3d_vertex_t> batch_verts;
    static std::vector<uint32_t> batch_idx;
    batch_verts.clear();
    batch_idx.clear();
    batch_verts.reserve(g_surface_flares.size() * 4u);
    batch_idx.reserve(g_surface_flares.size() * 6u);

    for (const auto& fl : g_surface_flares) {
        if (fl.origin[2] > max_z) continue;
        vec3_t to_cam;
        VectorSubtract(refdef.viewOrigin, fl.origin, to_cam);
        float dist2 = DotProduct(to_cam, to_cam);
        if (dist2 < 256.0f || dist2 > 2560000.0f) continue;
        float dist = sqrtf(dist2);
        float inv_dist = 1.0f / dist;
        float facing = DotProduct(to_cam, fl.normal) * inv_dist;
        if (facing <= 0.05f) continue;

        float atten = facing * (1.0f - dist * (1.0f / 1600.0f)) * intensity;
        if (atten <= 0.02f) continue;

        vec3_t r, u;
        VectorScale(r_locals.right, fl.radius, r);
        VectorScale(r_locals.up, fl.radius, u);
        float col[4] = { fl.color[0] * atten, fl.color[1] * atten, fl.color[2] * atten, atten };
        const uint32_t rgba = ufo_pack_rgba(col);
        const uint32_t base_v = (uint32_t)batch_verts.size();
        ::r_mesh3d_vertex_t v[4];
        memset(v, 0, sizeof(v));
        for (int k = 0; k < 3; ++k) {
            v[0].pos[k] = fl.origin[k] - r[k] + u[k];
            v[1].pos[k] = fl.origin[k] + r[k] + u[k];
            v[2].pos[k] = fl.origin[k] + r[k] - u[k];
            v[3].pos[k] = fl.origin[k] - r[k] - u[k];
        }
        v[0].uv[0] = 0.0f; v[0].uv[1] = 0.0f;
        v[1].uv[0] = 1.0f; v[1].uv[1] = 0.0f;
        v[2].uv[0] = 1.0f; v[2].uv[1] = 1.0f;
        v[3].uv[0] = 0.0f; v[3].uv[1] = 1.0f;
        for (int k = 0; k < 4; ++k) {
            v[k].normal[2] = 1.0f;
            v[k].rgba = rgba;
            batch_verts.push_back(v[k]);
        }
        batch_idx.push_back(base_v + 0u);
        batch_idx.push_back(base_v + 1u);
        batch_idx.push_back(base_v + 2u);
        batch_idx.push_back(base_v + 0u);
        batch_idx.push_back(base_v + 2u);
        batch_idx.push_back(base_v + 3u);
    }

    if (!batch_idx.empty()) {
        Mat4 id = mat4_identity();
        static const float white4[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        ::R_Mesh3D_DrawImmediate(batch_verts.data(), (uint32_t)batch_verts.size(),
                                 batch_idx.data(), (uint32_t)batch_idx.size(),
                                 id.m, (::qhandle_t)img->texnum, (::qhandle_t)g_white_tex,
                                 R_M3D_DEPTH_TEST | R_M3D_BLEND_ADD, white4);
        refdef.batchCount++;
    }
}

struct BatchedBox {
    AABB box;
    float color[4];
};
static std::vector<BatchedBox> g_bboxes;

void R_DrawBoundingBox(const vec3_t absmins, const vec3_t absmaxs) {
    const float x0 = absmins[0], y0 = absmins[1], z0 = absmins[2];
    const float x1 = absmaxs[0], y1 = absmaxs[1], z1 = absmaxs[2];
    ::r_mesh3d_vertex_t v[8];
    memset(v, 0, sizeof(v));
    const float corners[8][3] = {
        {x0,y0,z0}, {x1,y0,z0}, {x1,y1,z0}, {x0,y1,z0},
        {x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1}
    };
    for (int i = 0; i < 8; ++i) {
        memcpy(v[i].pos, corners[i], sizeof(corners[i]));
        v[i].rgba = 0xFFFFFFFFu;
    }
    static const uint32_t edges[24] = {
        0,1, 1,2, 2,3, 3,0, 4,5, 5,6, 6,7, 7,4, 0,4, 1,5, 2,6, 3,7
    };
    Mat4 id = mat4_identity();
    ::R_Mesh3D_DrawImmediate(v, 8, edges, 24, id.m, (::qhandle_t)g_white_tex, (::qhandle_t)g_white_tex,
                             R_M3D_DEPTH_TEST | R_M3D_LINES | R_M3D_BLEND_ALPHA, g_cur_color);
}

void R_DrawBoundingBoxBatched(const vec3_t absmins, const vec3_t absmaxs) {
    BatchedBox bb;
    bb.box.set(absmins, absmaxs);
    Vector4Copy(g_cur_color, bb.color);
    g_bboxes.push_back(bb);
}

void R_DrawBoundingBoxes(void) {
    if (g_bboxes.empty()) return;
    static std::vector<::r_mesh3d_vertex_t> batch_verts;
    static std::vector<uint32_t> batch_idx;
    batch_verts.clear();
    batch_idx.clear();
    batch_verts.reserve(g_bboxes.size() * 8u);
    batch_idx.reserve(g_bboxes.size() * 24u);
    static const uint32_t edges[24] = {
        0,1, 1,2, 2,3, 3,0, 4,5, 5,6, 6,7, 7,4, 0,4, 1,5, 2,6, 3,7
    };
    for (const auto& b : g_bboxes) {
        const float x0 = b.box.mins[0], y0 = b.box.mins[1], z0 = b.box.mins[2];
        const float x1 = b.box.maxs[0], y1 = b.box.maxs[1], z1 = b.box.maxs[2];
        const float corners[8][3] = {
            {x0,y0,z0}, {x1,y0,z0}, {x1,y1,z0}, {x0,y1,z0},
            {x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1}
        };
        const uint32_t rgba = ufo_pack_rgba(b.color);
        const uint32_t base_v = (uint32_t)batch_verts.size();
        for (int i = 0; i < 8; ++i) {
            ::r_mesh3d_vertex_t v;
            memset(&v, 0, sizeof(v));
            memcpy(v.pos, corners[i], sizeof(corners[i]));
            v.rgba = rgba;
            batch_verts.push_back(v);
        }
        for (int e = 0; e < 24; ++e) {
            batch_idx.push_back(base_v + edges[e]);
        }
    }
    if (!batch_idx.empty()) {
        Mat4 id = mat4_identity();
        static const float white4[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        ::R_Mesh3D_DrawImmediate(batch_verts.data(), (uint32_t)batch_verts.size(),
                                 batch_idx.data(), (uint32_t)batch_idx.size(),
                                 id.m, (::qhandle_t)g_white_tex, (::qhandle_t)g_white_tex,
                                 R_M3D_DEPTH_TEST | R_M3D_LINES | R_M3D_BLEND_ALPHA, white4);
        refdef.batchCount++;
    }
    g_bboxes.clear();
}

void R_DrawTexturedBox(const vec3_t absmins, const vec3_t absmaxs) {
    R_DrawBoundingBox(absmins, absmaxs);
}

/* =========================================================================
 * 3D Earth Geoscape Globe, 2D Flat Map, & Map Markers (r_geoscape.h)
 * ========================================================================= */

static std::vector<::r_mesh3d_vertex_t> g_earth_verts;
static std::vector<uint32_t> g_earth_indices;
static ::r_mesh3d_geom_t g_earth_geom = { 0 };

static void build_earth_sphere_mesh(int slices, int stacks, float radius) {
    if (g_earth_geom.handle) {
        ::R_Mesh3D_Release(g_earth_geom);
        g_earth_geom.handle = 0;
    }
    g_earth_verts.clear();
    g_earth_indices.clear();

    const float drho = (float)M_PI / (float)stacks;
    const float dtheta = 2.0f * (float)M_PI / (float)slices;

    for (int i = 0; i <= stacks; ++i) {
        const float rho = (float)i * drho;
        const float srho = sinf(rho);
        const float crho = cosf(rho);
        const float v_tc = 1.0f - rho / (float)M_PI;
        for (int j = 0; j <= slices; ++j) {
            const float theta = (float)j * dtheta;
            const float stheta = -sinf(theta);
            const float ctheta = cosf(theta);
            /* Match UFO:AI's glScalef(2,1,1) on texture matrix with s = theta / (4*PI) => u = theta / (2*PI) */
            const float u_tc = theta / (2.0f * (float)M_PI);

            ::r_mesh3d_vertex_t vert;
            vert.normal[0] = stheta * srho;
            vert.normal[1] = ctheta * srho;
            vert.normal[2] = crho;
            vert.pos[0] = vert.normal[0] * radius;
            vert.pos[1] = vert.normal[1] * radius;
            vert.pos[2] = vert.normal[2] * radius;
            vert.uv[0] = u_tc;
            vert.uv[1] = v_tc;
            vert.lm_uv[0] = u_tc;
            vert.lm_uv[1] = v_tc;
            vert.rgba = 0xFFFFFFFFu;
            g_earth_verts.push_back(vert);
        }
    }

    const int row = slices + 1;
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            uint32_t a = (uint32_t)(i * row + j);
            uint32_t b = (uint32_t)((i + 1) * row + j);
            uint32_t c = (uint32_t)((i + 1) * row + j + 1);
            uint32_t d = (uint32_t)(i * row + j + 1);
            g_earth_indices.push_back(a);
            g_earth_indices.push_back(b);
            g_earth_indices.push_back(c);
            g_earth_indices.push_back(a);
            g_earth_indices.push_back(c);
            g_earth_indices.push_back(d);
        }
    }

    g_earth_geom = ::R_Mesh3D_Compile(g_earth_verts.data(), (uint32_t)g_earth_verts.size(),
                                      g_earth_indices.data(), (uint32_t)g_earth_indices.size());
}

void R_SphereGenerate(sphere_t* sphere, const int tris, const float radius) {
    if (!sphere) return;
    OBJZERO(*sphere);
    sphere->num_tris = tris;
    (void)radius;
}

void R_SphereInit(void) {
    r_sphereDetails = Cvar_Get("r_sphereDetails", "1.0", CVAR_ARCHIVE, "Globe tessellation factor");
    build_earth_sphere_mesh(64, 32, EARTH_RADIUS);
}

void R_SphereRender(const sphere_t* /*sphere*/, const vec3_t /*pos*/, const vec3_t /*rotate*/,
                    const float /*scale*/, const vec4_t /*lightPos*/) {}

void R_Draw3DGlobe(const vec2_t pos, const vec2_t size, int day, int second, const vec3_t rotate,
                   float zoom, const char* map, bool /*disableSolarRender*/, float ambient,
                   bool overlayNation, bool overlayXVI, bool overlayRadar,
                   image_t* r_xviTexture, image_t* r_radarTexture, bool renderNationGlow) {
    if (!g_earth_geom.handle) build_earth_sphere_mesh(64, 32, EARTH_RADIUS);
    if (!g_earth_geom.handle) return;

    const float nx = pos[0] * viddef.rx;
    const float ny = pos[1] * viddef.ry;
    const float nw = size[0] * viddef.rx;
    const float nh = size[1] * viddef.ry;
    const float cx = nx + nw * 0.5f;
    const float cy = ny + nh * 0.5f;
    const float fullscale = zoom / STANDARD_3D_ZOOM;

    /* Cached globe texture lookup (invalidated when map, lodDir, season, or images reset) */
    const float season = (float)(day % 365) / (365.0f / 12.0f);
    const int currSeason = ((int)floorf(season)) % 12;
    const char* lod = r_config.lodDir[0] ? r_config.lodDir : "med";
    const char* map_key = map ? map : "";
    if (Q_strcasecmp(s_globe_cache_map, map_key) != 0 ||
        Q_strcasecmp(s_globe_cache_lod, lod) != 0 ||
        s_globe_cache_season != currSeason) {
        Q_strncpyz(s_globe_cache_map, map_key, sizeof(s_globe_cache_map));
        Q_strncpyz(s_globe_cache_lod, lod, sizeof(s_globe_cache_lod));
        s_globe_cache_season = currSeason;
        s_globe_stars_img = R_FindImage(va("pics/geoscape/%s_stars", map_key), it_wrappic);
        image_t* et = R_FindImage(va("pics/geoscape/%s/%s_season_%02d", lod, map_key, currSeason), it_wrappic);
        if (!et || et == r_noTexture)
            et = R_FindImage(va("pics/geoscape/med/%s_season_%02d", map_key, currSeason), it_wrappic);
        if (!et || et == r_noTexture)
            et = R_FindImage(va("pics/geoscape/low/%s_season_%02d", map_key, currSeason), it_wrappic);
        if (!et || et == r_noTexture)
            et = R_FindImage(va("pics/geoscape/%s_day", map_key), it_wrappic);
        s_globe_earth_img = et;
        s_globe_nations_img = nullptr;
        s_globe_nations_glow_img = nullptr;
        s_globe_xvi_img = nullptr;
    }

    /* Starfield backdrop */
    image_t* stars = s_globe_stars_img;
    if (stars && stars != r_noTexture && stars->texnum) {
        vec4_t white = { 1, 1, 1, 1 };
        R_FnTech2_DrawPixelQuad(nx, ny, nw, nh, 0.0f, 0.0f, 2.0f, 1.5f, stars->texnum, white);
    }

    image_t* earthTex = s_globe_earth_img;

    /* Solar vector matching UFO:AI's exact orbital geometry */
    const float q = (float)((day % 365) * 86400 + second) * (2.0f * (float)M_PI / (86400.0f * 365.0f));
    const float a = cosf(q) * 0.397748476f; /* sin(23.439 deg) */
    const float sqrta = sqrtf(std::max(0.0f, 0.5f * (1.0f - a * a)));
    const float p = (float)(second - 86400 / 4) * (2.0f * (float)M_PI / 86400.0f);
    vec3_t sunDir = { cosf(p) * sqrta, -sinf(p) * sqrta, a };

    /* Transform sun direction by globe rotation so shader N.L matches world-rotated normals */
    Mat4 rot = mat4_rotate(rotate[YAW], 1, 0, 0);
    rot = mat4_mul(rot, mat4_rotate(rotate[ROLL], 0, 1, 0));
    rot = mat4_mul(rot, mat4_rotate(rotate[PITCH], 0, 0, 1));
    vec3_t sunWorld;
    sunWorld[0] = rot.m[0] * sunDir[0] + rot.m[4] * sunDir[1] + rot.m[8]  * sunDir[2];
    sunWorld[1] = rot.m[1] * sunDir[0] + rot.m[5] * sunDir[1] + rot.m[9]  * sunDir[2];
    sunWorld[2] = rot.m[2] * sunDir[0] + rot.m[6] * sunDir[1] + rot.m[10] * sunDir[2];

    ::r_mesh3d_view_t v;
    memset(&v, 0, sizeof(v));
    v.x = 0; v.y = 0;
    v.width = (int)viddef.context.width;
    v.height = (int)viddef.context.height;
    v.enable_scissor = true;
    v.scissor_px.left   = (int)floorf(nx);
    v.scissor_px.top    = (int)floorf(ny);
    v.scissor_px.right  = (int)ceilf(nx + nw);
    v.scissor_px.bottom = (int)ceilf(ny + nh);
    v.clear_depth = true;
    Mat4 proj = mat4_ortho(0.0f, (float)viddef.context.width, (float)viddef.context.height, 0.0f,
                           -9999.0f, 9999.0f);
    Mat4 view = mat4_identity();
    memcpy(v.proj_matrix, proj.m, sizeof(proj.m));
    memcpy(v.view_matrix, view.m, sizeof(view.m));
    VectorCopy(sunWorld, v.light_dir);
    float amb = std::max(0.35f, ambient + 0.35f);
    v.ambient_rgb[0] = v.ambient_rgb[1] = v.ambient_rgb[2] = amb;
    v.diffuse_rgb[0] = v.diffuse_rgb[1] = v.diffuse_rgb[2] = 1.65f;

    Mat4 earthMat = mat4_translate(cx, cy, 0.0f);
    earthMat = mat4_mul(earthMat, mat4_scale(fullscale * viddef.rx, fullscale * viddef.ry, fullscale));
    earthMat = mat4_mul(earthMat, rot);

    ::R_Mesh3D_BeginView(&v);

    /* Opaque Earth globe (ignore alpha channel which holds city-lights mask) */
    const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    if (earthTex && earthTex->texnum) {
        ::R_Mesh3D_DrawCompiled(g_earth_geom, earthMat.m, (::qhandle_t)earthTex->texnum,
                                (::qhandle_t)g_white_tex,
                                R_M3D_DEPTH_TEST | R_M3D_DEPTH_WRITE | R_M3D_LIT, white);
    }

    /* Nation borders overlay */
    if (overlayNation) {
        if (!s_globe_nations_img)
            s_globe_nations_img = R_FindImage(va("pics/geoscape/%s_nations_overlay", map_key), it_wrappic);
        image_t* nat = s_globe_nations_img;
        if (nat && nat != r_noTexture && nat->texnum) {
            ::R_Mesh3D_DrawCompiled(g_earth_geom, earthMat.m, (::qhandle_t)nat->texnum,
                                    (::qhandle_t)g_white_tex,
                                    R_M3D_DEPTH_TEST | R_M3D_BLEND_ALPHA, white);
        }
        if (renderNationGlow) {
            if (!s_globe_nations_glow_img)
                s_globe_nations_glow_img = R_FindImage(va("pics/geoscape/%s_nations_overlay_glow", map_key), it_wrappic);
            image_t* glow = s_globe_nations_glow_img;
            if (glow && glow != r_noTexture && glow->texnum) {
                ::R_Mesh3D_DrawCompiled(g_earth_geom, earthMat.m, (::qhandle_t)glow->texnum,
                                        (::qhandle_t)g_white_tex,
                                        R_M3D_DEPTH_TEST | R_M3D_BLEND_ADD, white);
            }
        }
    }

    /* XVI spread overlay (masked by r_xviTexture alpha via R_M3D_SECOND_ALPHA) */
    if (overlayXVI && r_xviTexture && r_xviTexture->texnum) {
        if (!s_globe_xvi_img)
            s_globe_xvi_img = R_FindImage(va("pics/geoscape/%s_xvi_overlay", map_key), it_wrappic);
        image_t* xvi = s_globe_xvi_img;
        if (xvi && xvi != r_noTexture && xvi->texnum) {
            ::R_Mesh3D_DrawCompiled(g_earth_geom, earthMat.m, (::qhandle_t)xvi->texnum,
                                    (::qhandle_t)r_xviTexture->texnum,
                                    R_M3D_DEPTH_TEST | R_M3D_BLEND_ALPHA | R_M3D_SECOND_ALPHA, white);
        }
    }

    /* Radar coverage overlay */
    if (overlayRadar && r_radarTexture && r_radarTexture->texnum) {
        ::R_Mesh3D_DrawCompiled(g_earth_geom, earthMat.m, (::qhandle_t)r_radarTexture->texnum,
                                (::qhandle_t)g_white_tex,
                                R_M3D_DEPTH_TEST | R_M3D_BLEND_ALPHA, white);
    }

    ::R_Mesh3D_EndView();

    /* Atmosphere halo */
    if (!s_halo_img)
        s_halo_img = R_FindImage("pics/geoscape/map_earth_halo", it_pic);
    image_t* halo = s_halo_img;
    if (halo && halo != r_noTexture && halo->texnum) {
        const float ex = fullscale * 20500.0f * viddef.rx;
        const float ey = fullscale * 20500.0f * viddef.ry;
        R_FnTech2_DrawPixelQuad(cx - ex * 0.5f, cy - ey * 0.5f, ex, ey,
                                0.0f, 0.0f, 1.0f, 1.0f, halo->texnum, white);
    }
}

void R_DrawFlatGeoscape(const vec2_t nodePos, const vec2_t nodeSize, float /*p*/, float cx, float cy, float iz,
                        const char* map, bool overlayNation, bool overlayXVI, bool overlayRadar,
                        image_t* /*r_dayandnightTexture*/, image_t* r_xviTexture, image_t* r_radarTexture) {
    const float nx = nodePos[0] * viddef.rx;
    const float ny = nodePos[1] * viddef.ry;
    const float nw = nodeSize[0] * viddef.rx;
    const float nh = nodeSize[1] * viddef.ry;
    const float s0 = cx - iz;
    const float s1 = cx + iz;
    const float t0 = cy - iz;
    const float t1 = cy + iz;
    const vec4_t white = { 1, 1, 1, 1 };

    image_t* day = R_FindImage(va("pics/geoscape/%s_day", map), it_wrappic);
    if (day && day->texnum) {
        R_FnTech2_DrawPixelQuad(nx, ny, nw, nh, s0, t0, s1, t1, day->texnum, white);
    }
    if (overlayNation) {
        image_t* nat = R_FindImage(va("pics/geoscape/%s_nations_overlay", map), it_wrappic);
        if (nat && nat != r_noTexture && nat->texnum)
            R_FnTech2_DrawPixelQuad(nx, ny, nw, nh, s0, t0, s1, t1, nat->texnum, white);
    }
    if (overlayXVI && r_xviTexture && r_xviTexture->texnum) {
        R_FnTech2_DrawPixelQuad(nx, ny, nw, nh, s0, t0, s1, t1, r_xviTexture->texnum, white);
    }
    if (overlayRadar && r_radarTexture && r_radarTexture->texnum) {
        R_FnTech2_DrawPixelQuad(nx, ny, nw, nh, s0, t0, s1, t1, r_radarTexture->texnum, white);
    }
}

void R_Draw2DMapMarkers(const vec2_t screenPos, float direction, const char* model, int skin) {
    modelInfo_t mi;
    vec2_t sz = { 14.0f, 14.0f };
    vec3_t scale, center, position = {0,0,0}, angles = {0,0,0};
    OBJZERO(mi);
    mi.model = R_FindModel(model);
    if (!mi.model) return;
    mi.name = model; mi.origin = position; mi.angles = angles; mi.skin = skin;
    R_ModelAutoScale(sz, &mi, scale, center);
    mi.center = nullptr;

    Mat4 m = mat4_translate(screenPos[0] * viddef.rx, screenPos[1] * viddef.ry, 10.0f);
    m = mat4_mul(m, mat4_scale(viddef.rx, viddef.ry, 1.0f));
    m = mat4_mul(m, mat4_rotate(-90.0f + direction, 0, 0, 1));

    ::r_mesh3d_view_t v;
    memset(&v, 0, sizeof(v));
    v.width = (int)viddef.context.width; v.height = (int)viddef.context.height;
    Mat4 proj = mat4_ortho(0.0f, (float)v.width, (float)v.height, 0.0f, -9999.0f, 9999.0f);
    Mat4 view = mat4_identity();
    memcpy(v.proj_matrix, proj.m, sizeof(proj.m));
    memcpy(v.view_matrix, view.m, sizeof(view.m));
    v.light_dir[2] = 1.0f;
    v.ambient_rgb[0] = v.ambient_rgb[1] = v.ambient_rgb[2] = 0.6f;
    v.diffuse_rgb[0] = v.diffuse_rgb[1] = v.diffuse_rgb[2] = 0.6f;
    if (const clipRect_t* sc = active_scissor()) { v.enable_scissor = true; v.scissor_px = *sc; }

    g_in_2d_3d_view = true;
    g_ui_model_extra = m;
    ::R_Mesh3D_BeginView(&v);
    R_DrawModelDirect(&mi, nullptr, nullptr);
    ::R_Mesh3D_EndView();
    g_in_2d_3d_view = false;
}

void R_Draw3DMapMarkers(const vec2_t nodePos, const vec2_t nodeSize, const vec3_t rotate,
                        const vec2_t pos, float direction, float earthRadius,
                        const char* model, int skin) {
    modelInfo_t mi;
    vec2_t sz = { 14.0f, 14.0f };
    vec3_t scale, center, position = {0,0,0}, angles = {0,0,0};
    OBJZERO(mi);
    mi.model = R_FindModel(model);
    if (!mi.model) return;
    mi.name = model; mi.origin = position; mi.angles = angles; mi.skin = skin;
    R_ModelAutoScale(sz, &mi, scale, center);
    mi.center = nullptr;

    const float nx = nodePos[0] * viddef.rx;
    const float ny = nodePos[1] * viddef.ry;
    const float nw = nodeSize[0] * viddef.rx;
    const float nh = nodeSize[1] * viddef.ry;

    Mat4 m = mat4_translate(nx + nw * 0.5f, ny + nh * 0.5f, 10.0f);
    m = mat4_mul(m, mat4_scale(viddef.rx, viddef.ry, 1.0f));
    m = mat4_mul(m, mat4_rotate(-rotate[1], 1, 0, 0));
    m = mat4_mul(m, mat4_rotate( rotate[2], 0, 1, 0));
    m = mat4_mul(m, mat4_rotate(rotate[0] - pos[0], 0, 0, 1));
    m = mat4_mul(m, mat4_rotate(90.0f - pos[1], 1, 0, 0));
    m = mat4_mul(m, mat4_translate(0.0f, 0.0f, earthRadius));
    m = mat4_mul(m, mat4_rotate(90.0f + direction, 0, 0, 1));

    ::r_mesh3d_view_t v;
    memset(&v, 0, sizeof(v));
    v.width = (int)viddef.context.width; v.height = (int)viddef.context.height;
    Mat4 proj = mat4_ortho(0.0f, (float)v.width, (float)v.height, 0.0f, -9999.0f, 9999.0f);
    Mat4 view = mat4_identity();
    memcpy(v.proj_matrix, proj.m, sizeof(proj.m));
    memcpy(v.view_matrix, view.m, sizeof(view.m));
    v.light_dir[2] = 1.0f;
    v.ambient_rgb[0] = v.ambient_rgb[1] = v.ambient_rgb[2] = 0.6f;
    v.diffuse_rgb[0] = v.diffuse_rgb[1] = v.diffuse_rgb[2] = 0.6f;
    v.enable_scissor = true;
    v.scissor_px.left = (int)floorf(nx); v.scissor_px.top = (int)floorf(ny);
    v.scissor_px.right = (int)ceilf(nx + nw); v.scissor_px.bottom = (int)ceilf(ny + nh);

    g_in_2d_3d_view = true;
    g_ui_model_extra = m;
    ::R_Mesh3D_BeginView(&v);
    R_DrawModelDirect(&mi, nullptr, nullptr);
    ::R_Mesh3D_EndView();
    g_in_2d_3d_view = false;
}

void R_DrawBloom(void) {}

/* =========================================================================
 * Main 3D Battlescape Frame Render (R_RenderFrame)
 * ========================================================================= */

void R_SetupFrustum(void) {
    AngleVectors(refdef.viewAngles, r_locals.forward, r_locals.right, r_locals.up);
    if (r_isometric && r_isometric->integer) {
        VectorScale(r_locals.right, +1, r_locals.frustum[0].normal);
        VectorScale(r_locals.right, -1, r_locals.frustum[1].normal);
        VectorScale(r_locals.up,    +1, r_locals.frustum[2].normal);
        VectorScale(r_locals.up,    -1, r_locals.frustum[3].normal);
        for (int i = 0; i < 4; ++i) {
            r_locals.frustum[i].type = PLANE_ANYZ;
            r_locals.frustum[i].dist = DotProduct(refdef.viewOrigin, r_locals.frustum[i].normal);
        }
        float aspect = viddef.viewWidth > 0 ? ((float)viddef.viewHeight / (float)viddef.viewWidth) : 0.75f;
        r_locals.frustum[0].dist -= 10.0f * refdef.fieldOfViewX;
        r_locals.frustum[1].dist -= 10.0f * refdef.fieldOfViewX;
        r_locals.frustum[2].dist -= 10.0f * refdef.fieldOfViewX * aspect;
        r_locals.frustum[3].dist -= 10.0f * refdef.fieldOfViewX * aspect;
    } else {
        RotatePointAroundVector(r_locals.frustum[0].normal, r_locals.up,    r_locals.forward, -(90.0f - refdef.fieldOfViewX * 0.5f));
        RotatePointAroundVector(r_locals.frustum[1].normal, r_locals.up,    r_locals.forward,   90.0f - refdef.fieldOfViewX * 0.5f);
        RotatePointAroundVector(r_locals.frustum[2].normal, r_locals.right, r_locals.forward,   90.0f - refdef.fieldOfViewY * 0.5f);
        RotatePointAroundVector(r_locals.frustum[3].normal, r_locals.right, r_locals.forward, -(90.0f - refdef.fieldOfViewY * 0.5f));
        for (int i = 0; i < 4; ++i) {
            r_locals.frustum[i].type = PLANE_ANYZ;
            r_locals.frustum[i].dist = DotProduct(refdef.viewOrigin, r_locals.frustum[i].normal);
        }
    }
}

bool R_CullSphere(const vec3_t centre, const float radius, const unsigned int clipflags) {
    if (r_nocull && r_nocull->integer) return false;
    for (unsigned int i = 0; i < 4; ++i) {
        if (!(clipflags & (1u << i))) continue;
        if (DotProduct(centre, r_locals.frustum[i].normal) - r_locals.frustum[i].dist <= -radius)
            return true;
    }
    return false;
}

bool R_CullBspModel(const entity_t* e) {
    return !e || !e->model || !e->model->bsp.nummodelsurfaces;
}

bool R_CullMeshModel(const entity_t* e) {
    return !e || !e->model;
}

void R_DrawBspNormals(int /*tile*/) {}

void R_RenderFrame(void) {
    if (!refdef.ready && (refdef.rendererFlags & RDF_NOWORLDMODEL) == 0)
        return;

    const int vx = viddef.x;
    const int vy = viddef.y;
    const int vw = viddef.viewWidth > 0 ? viddef.viewWidth : (int)viddef.context.width;
    const int vh = viddef.viewHeight > 0 ? viddef.viewHeight : (int)viddef.context.height;
    if (vw <= 0 || vh <= 0) return;

    R_SetupFrustum();
    R_UpdateSustainedLights();

    /* Promote active sustained / dynamic combat lights into soft coronas when Enhanced FX is active */
    if (::R_EnhancedFX_IsEnabled()) {
        const float max_z = (float)(refdef.worldlevel + 1) * (float)UNIT_HEIGHT;
        for (int li = 0; li < refdef.numDynamicLights; ++li) {
            const light_t* dl = &refdef.dynamicLights[li];
            if (dl->origin[2] > max_z) continue;
            if (dl->radius > 8.0f) {
                vec3_t ccol = { dl->color[0] * 0.55f, dl->color[1] * 0.55f, dl->color[2] * 0.55f };
                R_AddCorona(dl->origin, std::min(dl->radius * 0.35f, 80.0f), ccol);
            }
        }
    }

    ::r_mesh3d_view_t mv;
    memset(&mv, 0, sizeof(mv));
    mv.x = vx; mv.y = vy; mv.width = vw; mv.height = vh;
    mv.clear_depth = true;
    if ((refdef.rendererFlags & RDF_NOWORLDMODEL) == 0) {
        mv.clear_color = true;
        mv.clear_rgba[0] = 0.04f; mv.clear_rgba[1] = 0.05f;
        mv.clear_rgba[2] = 0.07f; mv.clear_rgba[3] = 1.0f;
    }
    if (const clipRect_t* sc = active_scissor()) {
        mv.enable_scissor = true;
        mv.scissor_px = *sc;
    }

    const float aspect = (float)vw / (float)vh;
    Mat4 proj;
    if (r_isometric && r_isometric->integer) {
        float half_w = 10.0f * refdef.fieldOfViewX;
        float half_h = half_w / aspect;
        proj = mat4_ortho(-half_w, half_w, -half_h, half_h, -MAX_WORLD_WIDTH, MAX_WORLD_WIDTH);
    } else {
        const float znear = 4.0f;
        const float zfar = (float)MAX_WORLD_WIDTH;
        const float fov_y = refdef.fieldOfViewY > 1.0f ? refdef.fieldOfViewY : 50.0f;
        const float ymax = znear * tanf(fov_y * (float)M_PI / 360.0f);
        const float xmax = ymax * aspect;
        proj = mat4_frustum(-xmax, xmax, -ymax, ymax, znear, zfar);
    }

    Mat4 view = mat4_rotate(-90.0f, 1, 0, 0);
    view = mat4_mul(view, mat4_rotate(90.0f, 0, 0, 1));
    view = mat4_mul(view, mat4_rotate(-refdef.viewAngles[2], 1, 0, 0));
    view = mat4_mul(view, mat4_rotate(-refdef.viewAngles[0], 0, 1, 0));
    view = mat4_mul(view, mat4_rotate(-refdef.viewAngles[1], 0, 0, 1));
    view = mat4_mul(view, mat4_translate(-refdef.viewOrigin[0], -refdef.viewOrigin[1], -refdef.viewOrigin[2]));
    memcpy(r_locals.world_matrix, view.m, sizeof(r_locals.world_matrix));

    memcpy(mv.proj_matrix, proj.m, sizeof(proj.m));
    memcpy(mv.view_matrix, view.m, sizeof(view.m));
    mv.light_dir[0] = refdef.sunVector[0];
    mv.light_dir[1] = refdef.sunVector[1];
    mv.light_dir[2] = refdef.sunVector[2];
    mv.ambient_rgb[0] = std::max(0.35f, refdef.modelAmbientColor[0]);
    mv.ambient_rgb[1] = std::max(0.35f, refdef.modelAmbientColor[1]);
    mv.ambient_rgb[2] = std::max(0.35f, refdef.modelAmbientColor[2]);
    mv.diffuse_rgb[0] = std::max(0.55f, refdef.sunDiffuseColor[0]);
    mv.diffuse_rgb[1] = std::max(0.55f, refdef.sunDiffuseColor[1]);
    mv.diffuse_rgb[2] = std::max(0.55f, refdef.sunDiffuseColor[2]);

    ::R_Mesh3D_BeginView(&mv);

    /* World BSP tiles */
    if ((refdef.rendererFlags & RDF_NOWORLDMODEL) == 0 && (!r_drawworld || r_drawworld->integer)) {
        R_GetLevelSurfaceLists();
        R_ClearBspRRefs();
        for (int tile = 0; tile < r_numMapTiles; ++tile) {
            if (r_mapTiles[tile]) {
                R_AddBspRRef(&r_mapTiles[tile]->bsp, vec3_origin, vec3_origin, false);
            }
        }
    }

    /* Collect entity BSP submodels + draw entities */
    R_GetEntityLists();
    R_RenderOpaqueBspRRefs();
    R_RenderAlphaTestBspRRefs();

    if (!r_drawentities || r_drawentities->integer) {
        R_DrawOpaqueMeshEntities(r_opaque_mesh_entities);
        R_DrawOpaqueMeshEntities(r_special_entities);
    }

    R_RenderBlendBspRRefs();

    if (!r_drawentities || r_drawentities->integer) {
        R_DrawBlendMeshEntities(r_blend_mesh_entities);
        R_DrawNullEntities(r_null_entities);
    }

    R_DrawParticles();
    R_DrawCoronas();
    R_DrawFlares();
    R_DrawBoundingBoxes();

    ::R_Mesh3D_EndView();
}

/* =========================================================================
 * Renderer State, Thread, FBO, Shader, & Grass Compatibility Shims
 * ========================================================================= */

void R_BeginFrame(void) {
    r_locals.frame++;
    if (r_locals.frame > 0xffff) r_locals.frame = 1;
    refdef.brushCount = refdef.aliasCount = refdef.batchCount = 0;
    refdef.numEntities = refdef.numDynamicLights = refdef.numCoronas = 0;
    R_ClearBspRRefs();
    g_clip_stack.clear();
    g_mat_stack.clear();
    R_Color(nullptr);
}

void R_EndFrame(void) {
    g_clip_stack.clear();
    g_mat_stack.clear();
}

void R_DrawInitLocal(void) {}
void R_SetDefaultState(void) {}
void R_Setup2D(void) {}
void R_Setup3D(void) {}
static std::vector<GLfloat> g_state_verts_3d;
static std::vector<GLshort> g_state_verts_2d;
static std::vector<GLfloat> g_state_colors;
static std::vector<GLint>   g_state_indices;
static std::vector<GLfloat> g_state_normals;
static std::vector<GLfloat> g_state_tangents;
static std::vector<GLfloat> g_state_next_verts_3d;
static std::vector<GLfloat> g_state_next_normals;
static std::vector<GLfloat> g_state_next_tangents;
static std::vector<GLfloat> g_state_texcoords[MAX_GL_TEXUNITS];

void R_ReallocateStateArrays(int size) {
    if (size <= r_state.array_size && r_state.vertex_array_3d) return;
    int cap = std::max(size, GL_ARRAY_LENGTH_CHUNK);
    if (cap < r_state.array_size * 2) cap = r_state.array_size * 2;
    g_state_verts_3d.resize((size_t)cap * COMPONENTS_VERTEX_ARRAY3D);
    g_state_verts_2d.resize((size_t)cap * COMPONENTS_VERTEX_ARRAY2D);
    g_state_colors.resize((size_t)cap * COMPONENTS_COLOR_ARRAY);
    g_state_indices.resize((size_t)cap * COMPONENTS_INDEX_ARRAY);
    g_state_normals.resize((size_t)cap * COMPONENTS_NORMAL_ARRAY);
    g_state_tangents.resize((size_t)cap * COMPONENTS_TANGENT_ARRAY);
    g_state_next_verts_3d.resize((size_t)cap * COMPONENTS_VERTEX_ARRAY3D);
    g_state_next_normals.resize((size_t)cap * COMPONENTS_NORMAL_ARRAY);
    g_state_next_tangents.resize((size_t)cap * COMPONENTS_TANGENT_ARRAY);
    r_state.vertex_array_3d = g_state_verts_3d.data();
    r_state.vertex_array_2d = g_state_verts_2d.data();
    r_state.color_array = g_state_colors.data();
    r_state.index_array = g_state_indices.data();
    r_state.normal_array = g_state_normals.data();
    r_state.tangent_array = g_state_tangents.data();
    r_state.next_vertex_array_3d = g_state_next_verts_3d.data();
    r_state.next_normal_array = g_state_next_normals.data();
    r_state.next_tangent_array = g_state_next_tangents.data();
    r_state.array_size = cap;
}

void R_ReallocateTexunitArray(gltexunit_t* tu, int size) {
    if (!tu) return;
    int idx = (int)(tu - &r_state.texunits[0]);
    if (idx < 0 || idx >= MAX_GL_TEXUNITS) idx = 0;
    if (size <= tu->array_size && tu->texcoord_array) return;
    int cap = std::max(size, GL_ARRAY_LENGTH_CHUNK);
    if (cap < tu->array_size * 2) cap = tu->array_size * 2;
    g_state_texcoords[idx].resize((size_t)cap * COMPONENTS_TEXCOORD_ARRAY);
    tu->texcoord_array = g_state_texcoords[idx].data();
    tu->array_size = cap;
}
void R_TexEnv(GLenum /*value*/) {}
void R_TexOverride(vec4_t /*rgba*/) {}
void R_BlendFunc(GLenum src, GLenum dest) { r_state.blend_src = src; r_state.blend_dest = dest; }
bool R_SelectTexture(gltexunit_t* tu) { r_state.active_texunit = tu; return true; }
void R_BindTextureDebug(int /*texnum*/, const char*, int, const char*) {}
void R_BindTextureForTexUnit(GLuint /*texnum*/, gltexunit_t* /*tu*/) {}
void R_BindLightmapTexture(GLuint /*texnum*/) {}
void R_BindDeluxemapTexture(GLuint /*texnum*/) {}
void R_BindNormalmapTexture(GLuint /*texnum*/) {}
void R_BindBuffer(GLenum, GLenum, GLuint) {}
void R_BindArray(GLenum, GLenum, const void*) {}
void R_BindDefaultArray(GLenum) {}
void R_EnableStencilTest(bool e) { r_state.stencil_test_enabled = e; }
void R_EnableTexture(gltexunit_t* tu, bool e) { if (tu) tu->enabled = e; }
void R_EnableMultisample(bool e) { r_state.multisample_enabled = e; }
void R_EnableBlend(bool e) { r_state.blend_enabled = e; }
void R_EnableAlphaTest(bool e) { r_state.alpha_test_enabled = e; }
void R_EnableColorArray(bool e) { r_state.color_array_enabled = e; }
bool R_EnableLighting(r_program_t*, bool e) { r_state.lighting_enabled = e; return e; }
void R_EnableBumpmap(const image_t* nm) { r_state.active_normalmap = nm; }
void R_EnableWarp(r_program_t*, bool e) { r_state.warp_enabled = e; }
void R_EnableBlur(r_program_t*, bool e, r_framebuffer_t*, r_framebuffer_t*, int) { r_state.blur_enabled = e; }
void R_EnableShell(bool e) { r_state.shell_enabled = e; }
void R_EnableFog(bool e) { r_state.fog_enabled = e; }
void R_EnableDrawAsGlow(bool e) { r_state.draw_glow_enabled = e; }
void R_EnableGlowMap(const image_t* img) { r_state.glowmap_enabled = (img != nullptr); }
void R_EnableSpecularMap(const image_t* img, bool e) { r_state.specularmap_enabled = (img != nullptr && e); }
void R_EnableRoughnessMap(const image_t* img, bool e) { r_state.roughnessmap_enabled = (img != nullptr && e); }
void R_SetupSpotLight(int, const light_t*) {}
void R_DisableSpotLight(int) {}
void R_EnableAnimation(const mAliasMesh_t*, float, bool e) { r_state.animation_enabled = e; }
void R_UseMaterial(const material_t* m) { r_state.active_material = m; }

void R_InitFBObjects(void) {}
void R_ShutdownFBObjects(void) {}
r_framebuffer_t* R_CreateFramebuffer(int, int, int, bool, bool, unsigned int*) { return nullptr; }
void R_DeleteFBObject(r_framebuffer_t*) {}
void R_SetupViewport(r_framebuffer_t*, int, int, int, int) {}
void R_UseViewport(const r_framebuffer_t*) {}
void R_ResolveMSAA(const r_framebuffer_t*) {}
void R_UseFramebuffer(const r_framebuffer_t*) {}
void R_DrawBuffers(unsigned int) {}
void R_BindColorAttachments(unsigned int, unsigned int*) {}
bool R_EnableRenderbuffer(bool) { return false; }
bool R_RenderbufferEnabled(void) { return false; }

void R_InitThreads(void) { r_threadstate.state = THREAD_DEAD; }
void R_ShutdownThreads(void) { r_threadstate.state = THREAD_DEAD; }
int R_RunThread(void*) { return 0; }

void R_UseProgram(r_program_t* p) { r_state.active_program = p; }
void R_ShutdownPrograms(void) {}
void R_InitPrograms(void) {}
void R_AttributePointer(const char*, GLuint, const GLvoid*) {}
void R_EnableAttribute(const char*) {}
void R_DisableAttribute(const char*) {}
void R_ProgramParameter1f(const char*, GLfloat) {}
void R_ProgramParameter1fvs(const char*, GLint, GLfloat*) {}
void R_ProgramParameter1i(const char*, GLint) {}
void R_ProgramParameter2fv(const char*, GLfloat*) {}
void R_ProgramParameter2fvs(const char*, GLint, GLfloat*) {}
void R_ProgramParameter3fv(const char*, GLfloat*) {}
void R_ProgramParameter3fvs(const char*, GLint, GLfloat*) {}
void R_ProgramParameter4fv(const char*, GLfloat*) {}
void R_ProgramParameter4fvs(const char*, GLint, GLfloat*) {}
void R_ProgramParameterMatrix4fv(const char*, GLfloat*) {}
void R_InitParticleProgram(r_program_t*) {}
void R_UseParticleProgram(r_program_t*) {}
r_program_t* R_LoadProgram(const char*, programInitFunc_t, programUseFunc_t) { return nullptr; }
void R_RestartPrograms_f(void) {}

void R_ClearGrass() { g_surface_flares.clear(); }
void R_GenerateGrass() {}
void R_DrawGrass() {}

void R_ScreenShot(int /*x*/, int /*y*/, int /*w*/, int /*h*/, const char* /*filename*/, const char* /*format*/) {
    /* fnTech2's engine screenshot command handles render-target capture on both OpenGL and Vulkan */
}
void R_ScreenShot_f(void) {}
void R_ReinitOpenglContext(void) {}

void R_DrawSurfaces(const mBspSurfaces_t*, glElementIndex_t*) {}
void R_DrawMaterialSurfaces(const mBspSurfaces_t*, glElementIndex_t*) {}
void R_SetSurfaceBumpMappingParameters(const mBspSurface_t*, const image_t*, const image_t*) {}
void R_SetArrayState(const model_t*) {}
void R_ResetArrayState(void) {}

/* ---- Tag, Model AutoScale, Trace, and Matrix4x4 CPU helpers ---- */

static void R_ComputeGLMatrixFromTag(float* glMatrix, const mAliasTagOrientation_t* orient) {
    glMatrix[0]  = orient->axis[0][0]; glMatrix[4]  = orient->axis[1][0]; glMatrix[8]  = orient->axis[2][0]; glMatrix[12] = orient->origin[0];
    glMatrix[1]  = orient->axis[0][1]; glMatrix[5]  = orient->axis[1][1]; glMatrix[9]  = orient->axis[2][1]; glMatrix[13] = orient->origin[1];
    glMatrix[2]  = orient->axis[0][2]; glMatrix[6]  = orient->axis[1][2]; glMatrix[10] = orient->axis[2][2]; glMatrix[14] = orient->origin[2];
    glMatrix[3]  = 0.0f;               glMatrix[7]  = 0.0f;               glMatrix[11] = 0.0f;               glMatrix[15] = 1.0f;
}

int R_GetTagIndexByName(const model_t* mod, const char* tagName) {
    if (!mod || mod->alias.num_tags == 0 || !tagName) return -1;
    for (int i = 0; i < mod->alias.num_tags; ++i) {
        if (Q_streq(mod->alias.tags[i].name, tagName)) return i;
    }
    return -1;
}

void R_GetTags(const model_t* mod, const char* tagName, int currentFrame, int oldFrame,
               const mAliasTagOrientation_t** current, const mAliasTagOrientation_t** old) {
    const int index = R_GetTagIndexByName(mod, tagName);
    if (index == -1 || !mod->alias.tags[index].orient) {
        *current = nullptr;
        *old = nullptr;
        return;
    }
    const int maxF = mod->alias.num_frames > 0 ? mod->alias.num_frames - 1 : 0;
    const int cf = (currentFrame >= 0 && currentFrame <= maxF) ? currentFrame : 0;
    const int of = (oldFrame >= 0 && oldFrame <= maxF) ? oldFrame : 0;
    *current = &mod->alias.tags[index].orient[cf];
    *old = &mod->alias.tags[index].orient[of];
}

bool R_GetTagMatrix(const model_t* mod, const char* tagName, int frame, float matrix[16]) {
    const int index = R_GetTagIndexByName(mod, tagName);
    if (index == -1 || !mod->alias.tags[index].orient) return false;
    const int maxF = mod->alias.num_frames > 0 ? mod->alias.num_frames - 1 : 0;
    const int f = (frame >= 0 && frame <= maxF) ? frame : 0;
    R_ComputeGLMatrixFromTag(matrix, &mod->alias.tags[index].orient[f]);
    return true;
}

void R_InterpolateTransform(float backLerp, int /*numframes*/,
                            const mAliasTagOrientation_t* current,
                            const mAliasTagOrientation_t* old, float* interpolated) {
    if (backLerp <= 0.0f) {
        R_ComputeGLMatrixFromTag(interpolated, current);
        return;
    }
    if (backLerp >= 1.0f) {
        R_ComputeGLMatrixFromTag(interpolated, old);
        return;
    }
    mAliasTagOrientation_t tag;
    const float frontLerp = 1.0f - backLerp;
    for (int i = 0; i < 3; ++i) {
        tag.origin[i]  = old->origin[i]  * backLerp + current->origin[i]  * frontLerp;
        tag.axis[0][i] = old->axis[0][i] * backLerp + current->axis[0][i] * frontLerp;
        tag.axis[1][i] = old->axis[1][i] * backLerp + current->axis[1][i] * frontLerp;
        tag.axis[2][i] = old->axis[2][i] * backLerp + current->axis[2][i] * frontLerp;
    }
    VectorNormalizeFast(tag.axis[0]);
    VectorNormalizeFast(tag.axis[1]);
    VectorNormalizeFast(tag.axis[2]);
    R_ComputeGLMatrixFromTag(interpolated, &tag);
}

void R_ModelAutoScale(const vec2_t boxSize, modelInfo_t* mi, vec3_t scale, vec3_t center) {
    if (!mi || !mi->model) return;
    const float width  = mi->model->maxs[0] - mi->model->mins[0];
    const float height = mi->model->maxs[2] - mi->model->mins[2];
    const float factorX = width  > 0.0001f ? (boxSize[0] / width)  : 1.0f;
    const float factorY = height > 0.0001f ? (boxSize[1] / height) : 1.0f;
    const float size = std::min(factorX, factorY);
    VectorCenterFromMinsMaxs(mi->model->mins, mi->model->maxs, center);
    VectorNegate(center, center);
    VectorSet(scale, size, size, size);
    mi->center = center;
    mi->scale = scale;
}

void R_Trace(const vec3_t start, const vec3_t end, float size, int contentmask) {
    r_locals.tracenum++;
    if (r_locals.tracenum > 0xffff) r_locals.tracenum = 0;
    if (!refdef.mapTiles || refdef.mapTiles->numTiles <= 0) {
        OBJZERO(refdef.trace);
        refdef.trace.fraction = 1.0f;
        refdef.traceEntity = nullptr;
        return;
    }
    vec3_t mins, maxs;
    VectorSet(mins, -size, -size, -size);
    VectorSet(maxs,  size,  size,  size);
    AABB box(mins, maxs);
    refdef.trace = CM_CompleteBoxTrace(refdef.mapTiles, start, end, box, TRACING_ALL_VISIBLE_LEVELS, contentmask, 0);
    refdef.traceEntity = nullptr;
    float frac = refdef.trace.fraction;
    for (int i = 0; i < refdef.numEntities; ++i) {
        entity_t* ent = R_GetEntity(i);
        const model_t* m = ent ? ent->model : nullptr;
        if (!m || m->type != mod_bsp_submodel) continue;
        trace_t tr = CM_TransformedBoxTrace(refdef.mapTiles->mapTiles[m->bsp.maptile],
                                            start, end, box, m->bsp.firstnode,
                                            contentmask, 0, ent->origin, ent->angles);
        if (tr.fraction < frac) {
            refdef.trace = tr;
            refdef.traceEntity = ent;
            frac = tr.fraction;
        }
    }
}

void Matrix4x4_CreateFromQuakeEntity(matrix4x4_t* out, double x, double y, double z,
                                     double pitch, double yaw, double roll, double scale) {
    const double ay = yaw * torad, ap = pitch * torad, ar = roll * torad;
    const double sy = sin(ay), cy = cos(ay);
    const double sp = sin(ap), cp = cos(ap);
    const double sr = sin(ar), cr = cos(ar);
    if (scale == 0.0) scale = 1.0;
    out->m[0][0] = (cp * cy) * scale;
    out->m[0][1] = (sr * sp * cy + cr * -sy) * scale;
    out->m[0][2] = (cr * sp * cy + -sr * -sy) * scale;
    out->m[0][3] = x;
    out->m[1][0] = (cp * sy) * scale;
    out->m[1][1] = (sr * sp * sy + cr * cy) * scale;
    out->m[1][2] = (cr * sp * sy + -sr * cy) * scale;
    out->m[1][3] = y;
    out->m[2][0] = (-sp) * scale;
    out->m[2][1] = (sr * cp) * scale;
    out->m[2][2] = (cr * cp) * scale;
    out->m[2][3] = z;
    out->m[3][0] = 0.0;
    out->m[3][1] = 0.0;
    out->m[3][2] = 0.0;
    out->m[3][3] = 1.0;
}

void Matrix4x4_Invert_Simple(matrix4x4_t* out, const matrix4x4_t* in1) {
    const double len2 = in1->m[0][0] * in1->m[0][0] + in1->m[0][1] * in1->m[0][1] + in1->m[0][2] * in1->m[0][2];
    const double scale = (len2 > 1e-12) ? (1.0 / len2) : 1.0;
    out->m[0][0] = in1->m[0][0] * scale; out->m[0][1] = in1->m[1][0] * scale; out->m[0][2] = in1->m[2][0] * scale;
    out->m[1][0] = in1->m[0][1] * scale; out->m[1][1] = in1->m[1][1] * scale; out->m[1][2] = in1->m[2][1] * scale;
    out->m[2][0] = in1->m[0][2] * scale; out->m[2][1] = in1->m[1][2] * scale; out->m[2][2] = in1->m[2][2] * scale;
    out->m[0][3] = -(in1->m[0][3] * out->m[0][0] + in1->m[1][3] * out->m[0][1] + in1->m[2][3] * out->m[0][2]);
    out->m[1][3] = -(in1->m[0][3] * out->m[1][0] + in1->m[1][3] * out->m[1][1] + in1->m[2][3] * out->m[1][2]);
    out->m[2][3] = -(in1->m[0][3] * out->m[2][0] + in1->m[1][3] * out->m[2][1] + in1->m[2][3] * out->m[2][2]);
    out->m[3][0] = 0.0; out->m[3][1] = 0.0; out->m[3][2] = 0.0; out->m[3][3] = 1.0;
}

void Matrix4x4_Transform(const matrix4x4_t* in, const float v[3], float out[3]) {
    out[0] = (float)(v[0] * in->m[0][0] + v[1] * in->m[0][1] + v[2] * in->m[0][2] + in->m[0][3]);
    out[1] = (float)(v[0] * in->m[1][0] + v[1] * in->m[1][1] + v[2] * in->m[1][2] + in->m[1][3]);
    out[2] = (float)(v[0] * in->m[2][0] + v[1] * in->m[2][1] + v[2] * in->m[2][2] + in->m[2][3]);
}

void R_FnTech2_DrawWorldQuad(const float* model_mat4, const vec3_t pts[4], const vec2_t uvs[4],
                             int texnum, const vec4_t color, bool depth_test, bool additive) {
    ::r_mesh3d_vertex_t verts[4];
    for (int i = 0; i < 4; ++i) {
        verts[i].pos[0] = pts[i][0];
        verts[i].pos[1] = pts[i][1];
        verts[i].pos[2] = pts[i][2];
        verts[i].normal[0] = 0.0f;
        verts[i].normal[1] = 0.0f;
        verts[i].normal[2] = 1.0f;
        verts[i].uv[0] = uvs ? uvs[i][0] : 0.0f;
        verts[i].uv[1] = uvs ? uvs[i][1] : 0.0f;
        verts[i].lm_uv[0] = 0.0f;
        verts[i].lm_uv[1] = 0.0f;
        verts[i].rgba = 0xffffffffu;
    }
    static const uint32_t idx[6] = { 0, 1, 2, 0, 2, 3 };
    uint32_t flags = additive ? R_M3D_BLEND_ADD : R_M3D_BLEND_ALPHA;
    if (depth_test) flags |= R_M3D_DEPTH_TEST;
    float col[4] = { color[0], color[1], color[2], color[3] };
    ::qhandle_t tex = texnum ? (::qhandle_t)texnum : (::qhandle_t)g_white_tex;
    ::R_Mesh3D_DrawImmediate(verts, 4, idx, 6, model_mat4, tex, (::qhandle_t)g_white_tex, flags, col);
    refdef.batchCount++;
}

void R_FnTech2_DrawWorldTriFan(const float* model_mat4, const vec3_t* pts, int count,
                               const vec4_t color, bool depth_test) {
    if (!pts || count < 3) return;
    static std::vector<::r_mesh3d_vertex_t> verts;
    static std::vector<uint32_t> idx;
    verts.resize((size_t)count);
    for (int i = 0; i < count; ++i) {
        verts[(size_t)i].pos[0] = pts[i][0];
        verts[(size_t)i].pos[1] = pts[i][1];
        verts[(size_t)i].pos[2] = pts[i][2];
        verts[(size_t)i].normal[0] = 0.0f;
        verts[(size_t)i].normal[1] = 0.0f;
        verts[(size_t)i].normal[2] = 1.0f;
        verts[(size_t)i].uv[0] = 0.0f;
        verts[(size_t)i].uv[1] = 0.0f;
        verts[(size_t)i].lm_uv[0] = 0.0f;
        verts[(size_t)i].lm_uv[1] = 0.0f;
        verts[(size_t)i].rgba = 0xffffffffu;
    }
    idx.clear();
    idx.reserve((size_t)(count - 2) * 3u);
    for (int i = 1; i + 1 < count; ++i) {
        idx.push_back(0);
        idx.push_back((uint32_t)i);
        idx.push_back((uint32_t)(i + 1));
    }
    uint32_t flags = R_M3D_BLEND_ALPHA;
    if (depth_test) flags |= R_M3D_DEPTH_TEST;
    float col[4] = { color[0], color[1], color[2], color[3] };
    ::R_Mesh3D_DrawImmediate(verts.data(), (uint32_t)verts.size(), idx.data(), (uint32_t)idx.size(),
                             model_mat4, (::qhandle_t)g_white_tex, (::qhandle_t)g_white_tex, flags, col);
    refdef.batchCount++;
}

/* =========================================================================
 * Renderer Init / Shutdown & fnTech2 Bridge Hooks
 * ========================================================================= */

bool R_SetMode(void) { return true; }

bool R_Init(void) {
    Com_Printf("\n------- UFO:AI fnTech2 renderer bridge initialization -------\n");
    OBJZERO(r_config);
    r_config.rendererString = "fnTech2 unified renderer (OpenGL/Vulkan)";
    r_config.vendorString = "fnTech2";
    r_config.versionString = "2.5";
    r_config.maxTextureSize = 4096;
    r_config.maxTextureUnits = 4;
    r_config.maxAnisotropic = 16;
    Q_strncpyz(r_config.lodDir, "med", sizeof(r_config.lodDir));

    r_drawworld = Cvar_Get("r_drawworld", "1", 0);
    r_drawentities = Cvar_Get("r_drawentities", "1", 0);
    r_nocull = Cvar_Get("r_nocull", "0", 0);
    r_isometric = Cvar_Get("r_isometric", "0", CVAR_ARCHIVE);
    r_anisotropic = Cvar_Get("r_anisotropic", "4", CVAR_ARCHIVE);
    r_texture_lod = Cvar_Get("r_texture_lod", "0", CVAR_ARCHIVE);
    r_materials = Cvar_Get("r_materials", "1", CVAR_ARCHIVE);
    r_overridematerial = Cvar_Get("r_overridematerial", "0", 0);
    r_default_specular = Cvar_Get("r_default_specular", "0.2", 0);
    r_default_hardness = Cvar_Get("r_default_hardness", "0.2", 0);
    r_screenshot_format = Cvar_Get("r_screenshot_format", "png", CVAR_ARCHIVE);
    r_screenshot_jpeg_quality = Cvar_Get("r_screenshot_jpeg_quality", "75", CVAR_ARCHIVE);
    r_lightmap = Cvar_Get("r_lightmap", "0", 0);
    r_debug_normals = Cvar_Get("r_debug_normals", "0", 0);
    r_debug_tangents = Cvar_Get("r_debug_tangents", "0", 0);
    r_debug_lights = Cvar_Get("r_debug_lights", "0", 0);
    r_ext_texture_compression = Cvar_Get("r_ext_texture_compression", "0", CVAR_ARCHIVE);
    r_checkerror = Cvar_Get("r_checkerror", "0", 0);
    r_particles = Cvar_Get("r_particles", "1", CVAR_ARCHIVE);
    r_showbox = Cvar_Get("r_showbox", "0", 0);
    r_shadows = Cvar_Get("r_shadows", "0", CVAR_ARCHIVE);
    r_stencilshadows = Cvar_Get("r_stencilshadows", "0", CVAR_ARCHIVE);
    r_drawbuffer = Cvar_Get("r_drawbuffer", "GL_BACK", 0);
    r_driver = Cvar_Get("r_driver", "fntech2", 0);
    r_swapinterval = Cvar_Get("r_swapinterval", "1", CVAR_ARCHIVE);
    r_multisample = Cvar_Get("r_multisample", "0", CVAR_ARCHIVE);
    r_threads = Cvar_Get("r_threads", "0", CVAR_ARCHIVE);
    r_wire = Cvar_Get("r_wire", "0", 0);
    r_vertexbuffers = Cvar_Get("r_vertexbuffers", "0", 0);
    r_maxlightmap = Cvar_Get("r_maxlightmap", "512", 0);
    r_warp = Cvar_Get("r_warp", "1", CVAR_ARCHIVE);
    r_programs = Cvar_Get("r_programs", "0", CVAR_ARCHIVE);
    r_glsl_version = Cvar_Get("r_glsl_version", "1.10", 0);
    r_postprocess = Cvar_Get("r_postprocess", "0", CVAR_ARCHIVE);
    r_shownormals = Cvar_Get("r_shownormals", "0", 0);
    r_bumpmap = Cvar_Get("r_bumpmap", "0", CVAR_ARCHIVE);
    r_specular = Cvar_Get("r_specular", "0", CVAR_ARCHIVE);
    r_hardness = Cvar_Get("r_hardness", "0", CVAR_ARCHIVE);
    r_parallax = Cvar_Get("r_parallax", "0", CVAR_ARCHIVE);
    r_fog = Cvar_Get("r_fog", "1", CVAR_ARCHIVE);
    r_flares = Cvar_Get("r_flares", "1", CVAR_ARCHIVE);
    r_coronas = Cvar_Get("r_coronas", "1", CVAR_ARCHIVE);
    r_dynamic_lights = Cvar_Get("r_dynamic_lights", "1", CVAR_ARCHIVE);
    r_drawtags = Cvar_Get("r_drawtags", "0", 0);
    r_texturemode = Cvar_Get("r_texturemode", "GL_LINEAR_MIPMAP_LINEAR", CVAR_ARCHIVE);
    r_maxtexres = Cvar_Get("r_maxtexres", "2048", CVAR_ARCHIVE);

    R_InitImages();
    R_FontInit();
    R_SphereInit();
    R_InitThreads();
    return true;
}

void R_Shutdown(void) {
    g_surface_flares.clear();
    if (g_earth_geom.handle) {
        ::R_Mesh3D_Release(g_earth_geom);
        g_earth_geom.handle = 0;
    }
    for (uint32_t h : g_lm_handles) R_FnTech2_FreeRawTexture(h);
    g_lm_handles.clear();
    g_lm_pages_rgba.clear();
    R_FontShutdown();
    R_ShutdownModels(true);
    R_ShutdownImages();
    R_ShutdownThreads();
}

extern void VID_SyncFromHost(int width, int height);

static bool g_in_host_frame = false;

bool R_IsInFrame(void) {
    return g_in_host_frame;
}

void CL_Bridge_RenderFrame(void) {
    g_in_host_frame = true;
    SCR_UpdateScreen();
    g_in_host_frame = false;
}

void CL_Bridge_OnVideoModeChanged(int width, int height) {
    VID_SyncFromHost(width, height);
}

void CL_Bridge_OnRendererRestart(bool shutdown_only) {
    if (shutdown_only) {
        if (g_earth_geom.handle) {
            ::R_Mesh3D_Release(g_earth_geom);
            g_earth_geom.handle = 0;
        }
        R_FontCleanCache();
        for (uint32_t h : g_lm_handles) R_FnTech2_FreeRawTexture(h);
        for (int i = 0; i < r_numImages; ++i) {
            if (g_images[i].texnum) {
                R_FnTech2_FreeRawTexture(g_images[i].texnum);
                g_images[i].texnum = 0;
            }
        }
        if (g_white_tex) {
            ::R_UnregisterImage((::qhandle_t)g_white_tex);
            g_white_tex = 0;
        }
    } else {
        R_ReloadImages();
        lm_reload_after_renderer_restart();
        build_earth_sphere_mesh(64, 32, EARTH_RADIUS);
    }
}

} // namespace ufoai
