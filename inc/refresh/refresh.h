/*
Copyright (C) 1997-2001 Id Software, Inc.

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

#include "common/cvar.h"
#include "common/error.h"

#ifndef LUMINANCE
#define LUMINANCE(r, g, b) ((r) * 0.2126f + (g) * 0.7152f + (b) * 0.0722f)
#endif

#define MAX_DLIGHTS     64
#define MAX_ENTITIES    2048
#define MAX_PARTICLES   8192
#define MAX_LIGHTSTYLES 256

#define POWERSUIT_SCALE     4.0f
#define WEAPONSHELL_SCALE   0.5f

#define RF_TRACKER          BIT_ULL(32)
#define RF_RIMLIGHT         BIT_ULL(33)
#define RF_OUTLINE          BIT_ULL(34)
#define RF_OUTLINE_NODEPTH  BIT_ULL(35)
#define RF_BRIGHTSKIN       BIT_ULL(36)
#define RF_ITEM_COLORIZE    BIT_ULL(37)
#define RF_SPRITE           BIT_ULL(38) /* camera-facing image billboard (skin=qhandle_t, scale[0..1]=W,H) */

#define RF_SHELL_MASK       (RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE | \
                             RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM | RF_SHELL_LITE_GREEN)

#define DLIGHT_CUTOFF       64
#define DLIGHT_SPHERE       0
#define DLIGHT_SPOT         1

#define DLIGHT_SPOT_EMISSION_PROFILE_FALLOFF            0
#define DLIGHT_SPOT_EMISSION_PROFILE_AXIS_ANGLE_TEXTURE 1

typedef enum {
    DL_SHADOW_NONE = 0,
    DL_SHADOW_LIGHT = 1,
    DL_SHADOW_DYNAMIC = 2
} dlight_shadow_t;

typedef struct entity_s {
    qhandle_t           model;          // opaque type outside refresh
    vec3_t              angles;

    /*
    ** most recent data
    */
    vec3_t              origin;     // also used as RF_BEAM's "from"
    unsigned            frame;      // also used as RF_BEAM's diameter

    /*
    ** previous data for lerping
    */
    vec3_t              oldorigin;  // also used as RF_BEAM's "to"
    unsigned            oldframe;

    /*
    ** misc
    */
    float   backlerp;               // 0.0 = current, 1.0 = old
    int     skinnum;                // also used as RF_BEAM's palette index,
                                    // -1 => use rgba

    float   alpha;                  // ignore if RF_TRANSLUCENT isn't set
    color_t rgba;

    uint64_t    flags;
    int         id;
    int         owner_entity;

#define ENTITY_MAX_SUBOBJ_SKINS 8

    qhandle_t   skin;           // NULL for inline skin
    uint8_t     subobj_hide_mask; // bitmask of subobjects to skip (Kingpin MDX)
    qhandle_t   subobj_skins[ENTITY_MAX_SUBOBJ_SKINS]; // optional per-subobject skin handles
    vec3_t      scale;
    float       bottom_z; // for shadows
    uint16_t    hidden_mesh_mask; // per-mesh hide bitmask (Heretic II .fm nodes 0..15)

    /* Client-only player visibility overlay (single-pass Fresnel rim + grouped
     * clip-space stencil outline). Zero-initialized by default; only read when
     * RF_OUTLINE or RF_RIMLIGHT is set. */
    color_t     highlight_rgba;         // RGB = highlight color, A = outline alpha (0 => rgba)
    uint8_t     rim_strength;           // 0..255 integrated rim strength (0 => legacy standalone rim)
    uint8_t     outline_occluded_alpha; // 0..255 behind-wall alpha scale for RF_OUTLINE_NODEPTH
    uint8_t     outline_flags;          // bit 0: distance-adaptive width taper
    uint8_t     rim_floor;              // 0..255 minimum Fresnel rim fill
    float       outline_width;          // screen-space outline thickness in px (<= 0 => cvar)
    float       rim_power;              // Fresnel sharpness exponent 0..8 (<= 0 => legacy 2.0)

    struct entity_s *next;
} entity_t;

typedef struct {
    vec3_t  origin;
    vec3_t  transformed;
    vec3_t  color;
    float   radius;
    float   intensity; // note: this is different than Q2PRO and is a light
                       // intensity scalar, not a radius!
    vec4_t  cone;
    vec2_t  fade;

    // for culling, calculated at add time
    vec4_t  sphere;
    float   conecos;

    // optional dynamic shadow-map metadata (zero-initialized when unused)
    uint32_t shadow;
    int     shadow_resolution;
    int     shadow_lightstyle;
    int     shadow_owner_entity;
    int     shadow_source_index;
    uint32_t shadow_stable_id;
    bool    shadow_strict_pvs;
    bool    shadow_ignore_owner_casters;

    // optional spot-light metadata (zero-initialized for sphere lights)
    int     light_type;
    struct {
        int     emission_profile;
        vec3_t  direction;
        union {
            struct {
                float   cos_total_width;
                float   cos_falloff_start;
            };
            struct {
                float   total_width;
                qhandle_t texture;
            };
        };
    } spot;

    // REND-15: optional projected cookie / octahedral gobo / IESNA LM-63 slot
    uint8_t cookie_index;
    float   cookie_rotation;
} dlight_t;

#define PART_FLAG_WORLD_SCALE   BIT(0)  /* scale is in world units (half-extent = scale * 0.75) */
#define PART_FLAG_ADDITIVE      BIT(1)  /* additive blend (SRC_ALPHA, ONE) */
#define PART_FLAG_DECAL         BIT(2)  /* surface-oriented quad along dir normal */

typedef struct {
    vec3_t      origin;
    int         color;              // -1 => use rgba
    float       scale;
    float       alpha;
    color_t     rgba;
    float       brightness;
    qhandle_t   image;              // 0 => default procedural particle
    uint8_t     flags;              // PART_FLAG_*
    vec3_t      dir;                // surface normal for PART_FLAG_DECAL
    float       angle;              // billboard/decal roll rotation in degrees
} particle_t;

typedef struct {
    float   white;              // highest of RGB
} lightstyle_t;

typedef struct {
    int left, right, top, bottom;
} clipRect_t;

typedef struct {
    int         x, y, width, height;// in virtual screen coordinates
    float       fov_x, fov_y;
    vec3_t      vieworg;
    vec3_t      viewangles;
    vec4_t      screen_blend;       // rgba 0-1 full screen blend
    vec4_t      damage_blend;       // rgba 0-1 damage blend
    player_fog_t        fog;
    player_heightfog_t  heightfog;
    bool        fog_radial;         // Q2RE/Q1RE fog model: Euclidean eye distance
    bool        fog_sky_brush;      // Q2RE: apply global radial fog to in-place sky brush faces
    float       frametime;          // seconds since last video frame
    float       time;               // time is used to auto animate
    vec4_t      blendo_bloom;       // SDR sample step, gain (0 = standard bloom), spread
    float       dof_strength;       // wheel/slow-time DoF caller intensity [0..1]
    int         view_count;         // 0 or 1 = single view; >1 = split-screen (skip DoF)
    bool        dof_rect_enabled;   // restrict DOF to a virtual rect
    clipRect_t  dof_rect;
    int         rdflags;            // RDF_UNDERWATER, etc
    bool        extended;

    byte        *areabits;          // if not NULL, only areas with set bits will be drawn

    lightstyle_t    *lightstyles;   // [MAX_LIGHTSTYLES]

    int         num_entities;
    entity_t    *entities;

    int         num_dlights;
    dlight_t    *dlights;

    int         num_particles;
    particle_t  *particles;
} refdef_t;

enum {
    QGL_PROFILE_NONE,
    QGL_PROFILE_CORE,
    QGL_PROFILE_ES,
};

typedef struct {
    uint8_t     colorbits;
    uint8_t     depthbits;
    uint8_t     stencilbits;
    uint8_t     multisamples;
    bool        debug;
    uint8_t     profile;
    uint8_t     major_ver;
    uint8_t     minor_ver;
} r_opengl_config_t;

typedef enum {
    QVF_FULLSCREEN      = BIT(0),
    QVF_GAMMARAMP       = BIT(1),
    QVF_VIDEOSYNC       = BIT(2),
} vidFlags_t;

typedef struct {
    int         width;
    int         height;
    vidFlags_t  flags;
    int         phys_width;
    int         phys_height;
    int         crop_x;
    int         crop_y;
} refcfg_t;

extern refcfg_t r_config;

static inline int R_PhysicalWidth(void)
{
    return r_config.phys_width > 0 ? r_config.phys_width : r_config.width;
}

static inline int R_PhysicalHeight(void)
{
    return r_config.phys_height > 0 ? r_config.phys_height : r_config.height;
}

static inline bool R_CropActive(void)
{
    return (r_config.crop_x > 0 || r_config.crop_y > 0) &&
           r_config.width > 0 && r_config.height > 0;
}

typedef enum {
    IF_NONE             = 0,
    IF_PERMANENT        = BIT(0),   // not freed by R_EndRegistration()
    IF_TRANSPARENT      = BIT(1),   // known to be transparent
    IF_PALETTED         = BIT(2),   // loaded from 8-bit paletted format
    IF_UPSCALED         = BIT(3),   // upscaled
    IF_SCRAP            = BIT(4),   // put in scrap texture
    IF_TURBULENT        = BIT(5),   // turbulent surface (don't desaturate, etc)
    IF_REPEAT           = BIT(6),   // tiling image
    IF_NEAREST          = BIT(7),   // don't bilerp
    IF_OPAQUE           = BIT(8),   // known to be opaque
    IF_DEFAULT_FLARE    = BIT(9),   // default flare hack
    IF_CUBEMAP          = BIT(10),  // cubemap (or part of it)
    IF_CLASSIC_SKY      = BIT(11),  // split in two halves
    IF_SPECIAL          = BIT(12),  // 1x1 pixel pure white image
    IF_SRGB             = BIT(13),  // sRGB texture content
    IF_FAKE_EMISSIVE    = BIT(14),  // use fake emissive synthesis
    IF_EXACT            = BIT(15),  // exact sizing (no resample)

    // these flags affect R_RegisterImage() behavior (IF_OPTIONAL and IF_KEEP_EXTENSION
    // are load-time only; IF_NO_COLOR_ADJUST, IF_NOSCRAP, and IF_LINEAR are stored in image_t)
    IF_OPTIONAL         = BIT(16),  // don't warn if not found
    IF_KEEP_EXTENSION   = BIT(17),  // don't override extension
    IF_NO_COLOR_ADJUST  = BIT(22),  // skip gamma/saturation adjustments
    IF_NOSCRAP          = BIT(23),  // never place in the scrap atlas
    IF_LINEAR           = BIT(24),  // force bilinear sampling (modern UI/fonts)
    IF_MIPMAP           = BIT(25),  // generate full mip chain even for IT_SPRITE atlases
} imageflags_t;

typedef enum {
    IT_PIC,
    IT_FONT,
    IT_SKIN,
    IT_SPRITE,
    IT_WALL,
    IT_SKY,

    IT_MAX
} imagetype_t;

// called when the library is loaded
bool    R_Init(bool total);

// called before the library is unloaded
void    R_Shutdown(bool total);

// All data that will be used in a level should be
// registered before rendering any frames to prevent disk hits,
// but they can still be registered at a later time
// if necessary.
//
// EndRegistration will free any remaining data that wasn't registered.
// Any model_s or skin_s pointers from before the BeginRegistration
// are no longer valid after EndRegistration.
//
// Skins and images need to be differentiated, because skins
// are flood filled to eliminate mip map edge errors, and pics have
// an implicit "pics/" prepended to the name. (a pic name that starts with a
// slash will not use the "pics/" prefix or the ".pcx" postfix)
void    R_BeginRegistration(const char *map);
void    R_PrefetchModels(const char *const *names, int count);
void    R_PrefetchImages(const char *const *names, const imagetype_t *types,
                         const imageflags_t *flags, int count);
qhandle_t R_RegisterModel(const char *name);
qhandle_t R_RegisterImage(const char *name, imagetype_t type,
                          imageflags_t flags);
qhandle_t R_RegisterRawImage(const char *name, int width, int height, byte *pic,
                             imagetype_t type, imageflags_t flags);
void    R_UnregisterImage(qhandle_t handle);
void    R_SetSky(const char *name, float rotate, bool autorotate, const vec3_t axis);
void    R_EndRegistration(void);

#define R_RegisterPic(name)     R_RegisterImage(name, IT_PIC, IF_PERMANENT)
#define R_RegisterTempPic(name) R_RegisterImage(name, IT_PIC, IF_NONE)
#define R_RegisterFont(name)    R_RegisterImage(name, IT_FONT, IF_PERMANENT)
#define R_RegisterSkin(name)    R_RegisterImage(name, IT_SKIN, IF_NONE)
#define R_RegisterSprite(name)  R_RegisterImage(name, IT_SPRITE, IF_NONE)

void    R_RenderFrame(const refdef_t *fd);
void    R_LightPoint(const vec3_t origin, vec3_t light);

void    R_SetClipRect(const clipRect_t *clip);
float   R_ClampScale(cvar_t *var);
void    R_SetScale(float scale);
void    R_DrawChar(int x, int y, int flags, int ch, color_t color, qhandle_t font);
void    R_DrawStretchChar(int x, int y, int w, int h, int flags, int ch, color_t color, qhandle_t font);
int     R_DrawStringStretch(int x, int y, int scale, int flags, size_t maxChars,
                            const char *string, color_t color, qhandle_t font);  // returns advanced x coord
static inline int R_DrawString(int x, int y, int flags, size_t maxChars,
                               const char *string, color_t color, qhandle_t font)
{
    return R_DrawStringStretch(x, y, 1, flags, maxChars, string, color, font);
}


// kfont stuff
typedef struct {
    uint16_t    x, y, w, h;
} kfont_char_t;

#define KFONT_ASCII_MIN         32
#define KFONT_ASCII_MAX         126

typedef struct {
    qhandle_t       pic;
    kfont_char_t    chars[KFONT_ASCII_MAX - KFONT_ASCII_MIN + 1];
    uint16_t        line_height;
    float           sw, sh;
} kfont_t;

const kfont_char_t *SCR_KFontLookup(const kfont_t *kfont, uint32_t codepoint);
void    SCR_LoadKFont(kfont_t *font, const char *filename);
int     R_DrawKFontChar(int x, int y, int scale, int flags, uint32_t codepoint, color_t color, const kfont_t *kfont);

bool    R_GetPicSize(int *w, int *h, qhandle_t pic);   // returns transparency bit
void    R_DrawPic(int x, int y, color_t color, qhandle_t pic);
void    R_DrawStretchPic(int x, int y, int w, int h, color_t color, qhandle_t pic);
void    R_DrawStretchSubPic(int x, int y, int w, int h,
                            float s1, float t1, float s2, float t2,
                            color_t color, qhandle_t pic);
void    R_DrawStretchRotatePic(int x, int y, int w, int h, color_t color, float angle, int pivot_x, int pivot_y, qhandle_t pic);
void    R_DrawKeepAspectPic(int x, int y, int w, int h, color_t color, qhandle_t pic);
void    R_DrawStretchRaw(int x, int y, int w, int h);
void    R_UpdateRawPic(int pic_w, int pic_h, const uint32_t *pic);
bool    R_UpdateImageRGBA(qhandle_t handle, int width, int height, const byte *pic);
bool    R_UpdateImageRGBASubRect(qhandle_t handle, int x, int y, int width, int height, const byte *pic);
void    R_TileClear(int x, int y, int w, int h, qhandle_t pic);
void    R_DrawFill8(int x, int y, int w, int h, int c);
void    R_DrawFill32(int x, int y, int w, int h, color_t color);

// Retained & batched 2D triangle geometry for modern UI backends (RmlUi)
typedef struct {
    float       pos[2];
    float       uv[2];
    uint32_t    rgba;
} r_ui_vertex_t;

typedef enum {
    R_UI_BLEND_ALPHA   = 0, // SRC_ALPHA, ONE_MINUS_SRC_ALPHA
    R_UI_BLEND_PREMUL  = 1, // ONE, ONE_MINUS_SRC_ALPHA
    R_UI_BLEND_ADD     = 2, // ONE, ONE
    R_UI_BLEND_REPLACE = 3, // blend disabled (replace destination RGBA)
} r_ui_blend_t;

typedef struct {
    uint32_t    handle;
} r_ui_geom_t;

r_ui_geom_t R_UI_CompileGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                                 const uint32_t *indices, uint32_t num_indices);
void        R_UI_RenderGeometry(r_ui_geom_t geom, float tx, float ty,
                                const float *transform_4x4, qhandle_t texture,
                                r_ui_blend_t blend, const clipRect_t *scissor_px);
void        R_UI_ReleaseGeometry(r_ui_geom_t geom);
void        R_UI_DrawGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                              const uint32_t *indices, uint32_t num_indices,
                              float tx, float ty, const float *transform_4x4,
                              qhandle_t texture, r_ui_blend_t blend,
                              const clipRect_t *scissor_px);

typedef struct {
    float       x, y, w, h;
    float       radius;
    float       border_width;
    uint32_t    fill_rgba;
    uint32_t    border_rgba;
    uint32_t    glow_rgba;
} r_ui_sdf_panel_t;

#define R_UI_MAX_OFFSCREEN_LAYERS 4u

void        R_UI_DrawRoundedRectSDF(const r_ui_sdf_panel_t *panel, const clipRect_t *scissor_px);
uint32_t    R_UI_PushLayer(const clipRect_t *scissor_px);
void        R_UI_CompositeLayer(uint32_t src_layer, uint32_t dst_layer,
                                r_ui_blend_t blend, float opacity,
                                const clipRect_t *scissor_px);
void        R_UI_PopLayer(void);
void        R_DrawMenuBlur(float strength);

// Unified 3D batched mesh API (OpenGL + Vulkan parity) used by multi-tile
// tactical/geoscape/UI-3D renderers such as UFO: Alien Invasion.
typedef struct {
    float       pos[3];
    float       normal[3];
    float       uv[2];
    float       lm_uv[2];
    uint32_t    rgba;
} r_mesh3d_vertex_t;

typedef enum {
    R_M3D_NONE         = 0,
    R_M3D_DEPTH_TEST   = BIT(0),
    R_M3D_DEPTH_WRITE  = BIT(1),
    R_M3D_CULL_BACK    = BIT(2),
    R_M3D_CULL_FRONT   = BIT(3),
    R_M3D_BLEND_ALPHA  = BIT(4),
    R_M3D_BLEND_ADD    = BIT(5),
    R_M3D_BLEND_FILTER = BIT(6),
    R_M3D_LIGHTMAP     = BIT(7),
    R_M3D_LIT          = BIT(8),
    R_M3D_ALPHA_TEST   = BIT(9),
    R_M3D_LINES        = BIT(10),
    R_M3D_DOUBLE_LIGHT = BIT(11),
    R_M3D_SECOND_ALPHA = BIT(12),
} r_mesh3d_flags_t;

typedef struct {
    int         x, y, width, height; // viewport in physical pixels (top-left origin)
    float       proj_matrix[16];     // OpenGL column-major 4x4 (perspective or ortho)
    float       view_matrix[16];     // OpenGL column-major 4x4
    float       light_dir[3];        // world-space directional light vector
    float       ambient_rgb[3];
    float       diffuse_rgb[3];
    bool        clear_color;
    bool        clear_depth;
    float       clear_rgba[4];
    bool        enable_scissor;
    clipRect_t  scissor_px;          // top-left origin physical pixels
} r_mesh3d_view_t;

typedef struct {
    uint32_t    handle;
} r_mesh3d_geom_t;

void            R_Mesh3D_BeginView(const r_mesh3d_view_t *view);
r_mesh3d_geom_t R_Mesh3D_Compile(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                 const uint32_t *indices, uint32_t num_indices);
void            R_Mesh3D_DrawCompiled(r_mesh3d_geom_t geom, const float *model_mat4,
                                      qhandle_t texture, qhandle_t lightmap,
                                      uint32_t flags, const float color[4]);
void            R_Mesh3D_Release(r_mesh3d_geom_t geom);
void            R_Mesh3D_DrawImmediate(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                       const uint32_t *indices, uint32_t num_indices,
                                       const float *model_mat4, qhandle_t texture,
                                       qhandle_t lightmap, uint32_t flags,
                                       const float color[4]);
void            R_Mesh3D_EndView(void);

// video mode and refresh state management entry points
void    R_BeginFrame(void);
void    R_EndFrame(void);
void    R_ModeChanged(int width, int height, int flags);
void    R_OnDisplayTopologyChanged(void);
bool    R_VideoSync(void);

void    GL_ExpireDebugObjects(void);
bool    R_SupportsPerPixelLighting(void);
bool    R_SupportsDebugLines(void);

typedef enum {
    R_GPU_CLASS_UNKNOWN = 0,
    R_GPU_CLASS_SOFTWARE,
    R_GPU_CLASS_INTEGRATED,
    R_GPU_CLASS_VIRTUAL,
    R_GPU_CLASS_DISCRETE,
} r_gpu_class_t;

typedef struct {
    bool          valid;
    bool          is_vulkan;
    bool          compute_supported;
    r_gpu_class_t gpu_class;
    uint32_t      dedicated_vram_mib;
    int           gl_major;
    int           gl_minor;
    bool          gl_es;
    char          vendor[128];
    char          renderer[128];
} r_hw_info_t;

r_opengl_config_t R_GetGLConfig(void);
bool    R_GetHardwareInfo(r_hw_info_t *out);
r_gpu_class_t R_ClassifyGLAdapter(const char *vendor, const char *renderer);

const char *R_NormalizeRendererName(const char *name);
const char *R_GetRendererName(void);
bool    R_IsVulkan(void);
bool    R_SelectRenderer(const char *name);
bool    R_VulkanCompiledIn(void);
bool    R_CaptureThumbnailTGA(const char *rel_path, int max_w, int max_h);

/* Q2MP-03: Competitive r_drawflat world surface override (shared GL + Vulkan). */
void    R_DrawFlat_SetPolicyAllowed(bool allowed);
void    R_DrawFlat_GetParams(int *out_mode, float out_wall[3], float out_floor[3]);
