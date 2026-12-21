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

#include "../ui/ui.h"
#include "../client.h"
#include "common/console_privacy.h"
#include "client/gamepad.h"
#include "client/save_ui.h"
#include "renderer/image_codec.h"
#include "client/ui_modern.h"
#include "client/presets.h"
#include "client/video.h"
#include "common/arena.h"
#include "common/aspect.h"
#include "common/async.h"
#include "common/files.h"
#include "common/storage.h"
#include "common/game_icon.h"
#include "common/game_profile.h"
#include "common/game_ui_spec.h"
#include "common/mapdb.h"
#include "common/net/net.h"
#include "common/online.h"
#include "anachronox/anox_game.h"
#include "q1/h2_defs.h"
#include "q1/q1_client.h"
#include "q1/q1_csqc.h"
#include "shared/kingpin_game.h"
#include "shared/sin_game.h"
#include "server/server.h"
#include "system/system.h"
#include "rml_bridge.h"

#if USE_RMLUI

#if USE_PNG
#include <png.h>
#include <setjmp.h>
#endif

extern bool RmlLogos_Find(const char *profile_key, const uint8_t **out_png, size_t *out_size);
extern bool RmlThemes_Find(const char *family_key, const char *slot, const uint8_t **out_png, size_t *out_size);

static void     *g_rml;
static uint32_t g_tex_seq;
static bool     g_initialized;
static bool     g_syncing_backend;
static bool     g_pending_switch_classic;
static qhandle_t *g_owned_textures;
static size_t   g_owned_texture_count;
static size_t   g_owned_texture_cap;
static uint32_t g_perf_frame_counter;
static int      g_hud_fps = 60;
static unsigned g_hud_last_ms;
static int      g_hud_frames;
static unsigned g_last_audio_dev_gen;
static unsigned g_last_gamepad_gen;
static uint32_t g_last_save_gen;
static uint32_t g_online_event_gen;
static uint32_t g_last_online_event_gen;
static bool     g_online_observer_attached;

static cvar_t   *ui_backend;
static cvar_t   *ui_rmlui;
static cvar_t   *ui_theme;
static cvar_t   *ui_hud_mode;
static cvar_t   *ui_text_scale;
static cvar_t   *ui_reduced_motion;
static cvar_t   *ui_reduced_flashing;
static cvar_t   *ui_opaque_backing;
static cvar_t   *ui_high_contrast;
static cvar_t   *ui_prompt_style;
static cvar_t   *ui_onScreenKeyboard;
static cvar_t   *ui_perf_log;

/* Live 3D player preview state */
typedef struct {
    char        model[MAX_QPATH];
    char        skin[MAX_QPATH];
    refdef_t    refdef;
    entity_t    entities[2];
    unsigned    anim_time;
    unsigned    anim_old_time;
    bool        loaded;
} modern_player_preview_t;

static modern_player_preview_t g_preview;

static float Host_DpiScale(void)
{
    float s = VID_GetDpiScaleFloat();
    if (s >= 1.0f && s <= 8.0f)
        return s;
    return 1.0f;
}

static bool ModernModeWanted(void)
{
    if (!ui_backend)
        return false;
    return !Q_stricmp(ui_backend->string, "modern") ||
           !Q_stricmp(ui_backend->string, "retained") ||
           !Q_stricmp(ui_backend->string, "rmlui");
}

static double Host_GetTimeSec(void)
{
    return (double)Sys_Microseconds() * 1e-6;
}

static void Host_Log(int level, const char *msg)
{
    if (!msg) return;
    if (level >= 2) {
        Com_EPrintf("[RmlUi] %s\n", msg);
    } else if (level == 1) {
        Com_WPrintf("[RmlUi] %s\n", msg);
    } else {
        Com_DPrintf("[RmlUi] %s\n", msg);
    }
}

static const char *Host_GetCvar(const char *name, char *buf, size_t buf_size)
{
    if (!name || !buf || !buf_size) return "";
    cvar_t *v = Cvar_FindVar(name);
    if (!v || !v->string) {
        buf[0] = '\0';
        return buf;
    }
    Q_strlcpy(buf, v->string, buf_size);
    return buf;
}

static void Host_SetCvar(const char *name, const char *val)
{
    if (!name || !val) return;
    cvar_t *v = Cvar_FindVar(name);
    if (v) {
        Cvar_SetByVar(v, val, FROM_CONSOLE);
    } else {
        Cvar_Get(name, val, CVAR_ARCHIVE);
        Cvar_Set(name, val);
    }
}

static void Host_ExecCmd(const char *cmd)
{
    if (!cmd || !*cmd) return;
    Cbuf_AddText(&cmd_buffer, cmd);
}

static const char *Host_GetProfileKey(void)
{
    const fntech2_game_profile_t *p = Com_ActiveGameProfile();
    return (p && p->key) ? p->key : "q2";
}

static const char *Host_GetProfileTitle(void)
{
    const fntech2_game_profile_t *p = Com_ActiveGameProfile();
    return (p && p->title) ? p->title : "Quake II";
}

static const char *Host_GetRendererName(void)
{
    const char *n = R_GetRendererName();
    return n ? n : "opengl";
}

static const char *Host_GetVersionString(void)
{
    return VERSION;
}

static const char *Host_GetActiveGameDir(void)
{
    const char *g = FS_ServerGameDir();
    if (g && *g) return g;
    return FS_BaseGame();
}

static const char *Host_GetBaseGameDir(void)
{
    const char *b = FS_BaseGame();
    return (b && *b) ? b : "baseq2";
}

static bool Host_IsInGame(void)
{
    if (Com_GameUsesQ1Runtime())
        return Q1_CL_IsActive();
    if (Com_GameIsBlendo())
        return cls.state == ca_active && sv_running && sv_running->integer == ss_game;
    return cls.state == ca_active;
}

static const char *Host_GetCurrentMapLabel(char *buf, size_t buf_size)
{
    if (!buf || buf_size == 0)
        return "";
    buf[0] = '\0';
    if (!Host_IsInGame())
        return buf;
    const char *src = NULL;
    if (Com_GameUsesQ1Runtime()) {
        src = q1_cl.levelname[0] ? q1_cl.levelname : q1_cl.model_names[1];
    } else {
        src = cl.configstrings[CS_NAME][0] ? cl.configstrings[CS_NAME] : cl.mapname;
    }
    if (src && *src) {
        Q_strlcpy(buf, src, buf_size);
    }
    return buf;
}

static bool Host_VulkanCompiled(void)
{
    return R_VulkanCompiledIn();
}

static char *Host_GetClipboard(void)
{
    if (vid && vid->get_clipboard_data)
        return vid->get_clipboard_data();
    return NULL;
}

static void Host_FreeClipboard(char *ptr)
{
    if (ptr)
        Z_Free(ptr);
}

static void Host_SetClipboard(const char *text)
{
    if (vid && vid->set_clipboard_data && text)
        vid->set_clipboard_data(text);
}

static bool Host_LoadVfsFile(const char *vpath, uint8_t **out_data, size_t *out_len)
{
    if (!vpath || !out_data || !out_len) return false;
    void *buf = NULL;
    int len = FS_LoadFile(vpath, &buf);
    if (len < 0 || !buf)
        return false;
    *out_data = (uint8_t *)buf;
    *out_len = (size_t)len;
    return true;
}

static void Host_FreeVfsFile(uint8_t *data)
{
    if (data)
        FS_FreeFile(data);
}

static bool Host_LoadVfsFileAsync(const char *vpath, uint8_t **out_data, size_t *out_len)
{
    if (!vpath || !out_data || !out_len) return false;
    byte *buf = NULL;
    size_t len = 0;
    int ret = FS_LoadFileMallocParallel(vpath, &buf, &len);
    if (ret < 0 || !buf) {
        free(buf);
        return false;
    }
    *out_data = (uint8_t *)buf;
    *out_len = len;
    return true;
}

static void Host_FreeVfsFileAsync(uint8_t *data)
{
    free(data);
}

static bool Host_VfsFileExists(const char *vpath)
{
    if (!vpath || !*vpath)
        return false;
    while (*vpath == '/' || *vpath == '\\')
        vpath++;
    return *vpath && FS_FileExists(vpath);
}

static bool Host_RunPresetAutoDetect(int *out_preset_id)
{
    experience_preset_t rec = PRESET_INVALID;
    if (!Presets_RunAutoDetect(&rec) || rec == PRESET_INVALID)
        return false;
    if (out_preset_id)
        *out_preset_id = (int)rec;
    return true;
}

static void Host_OnCloseMenu(void)
{
    if (g_rml)
        RmlBridge_CloseMenu(g_rml);
    Key_SetDest(Key_GetDest() & ~KEY_MENU);
}

static void Host_OnSwitchClassic(void)
{
    /* Defer switching out of RmlUi until UI_Modern_Frame() so DestroyRuntime()
     * never runs re-entrantly while RmlUi is still dispatching this click event. */
    g_pending_switch_classic = true;
}

static void Host_PlaySound(const char *sound)
{
    if (!sound || !*sound) return;
    char full_path[MAX_QPATH];
    if (Q_snprintf(full_path, sizeof(full_path), "sound/%s", sound) < sizeof(full_path)) {
        if (!FS_FileExists(full_path))
            return;
    }
    S_StartLocalSound(sound);
}

static uint32_t Host_CompileGeometry(const rml_bridge_vertex_t *verts, uint32_t nverts,
                                     const uint32_t *indices, uint32_t nindices)
{
    r_ui_geom_t g = R_UI_CompileGeometry((const r_ui_vertex_t *)verts, nverts, indices, nindices);
    return g.handle;
}

static void Host_RenderGeometry(uint32_t geom, float tx, float ty,
                                const float *transform_4x4, uint32_t texture,
                                bool premul, const rml_bridge_rect_t *scissor)
{
    r_ui_geom_t g = { geom };
    clipRect_t clip;
    const clipRect_t *clip_p = NULL;
    if (scissor) {
        clip.left = scissor->left;
        clip.top = scissor->top;
        clip.right = scissor->right;
        clip.bottom = scissor->bottom;
        clip_p = &clip;
    }
    R_UI_RenderGeometry(g, tx, ty, transform_4x4, (qhandle_t)texture,
                        premul ? R_UI_BLEND_PREMUL : R_UI_BLEND_ALPHA, clip_p);
}

static void Host_ReleaseGeometry(uint32_t geom)
{
    r_ui_geom_t g = { geom };
    R_UI_ReleaseGeometry(g);
}

static void Host_TrackOwnedTexture(qhandle_t handle)
{
    if (!handle) return;
    for (size_t i = 0; i < g_owned_texture_count; ++i) {
        if (g_owned_textures[i] == handle)
            return;
    }
    if (g_owned_texture_count >= g_owned_texture_cap) {
        size_t new_cap = g_owned_texture_cap ? g_owned_texture_cap * 2 : 32;
        qhandle_t *grown = Z_Realloc(g_owned_textures, new_cap * sizeof(*grown));
        g_owned_textures = grown;
        g_owned_texture_cap = new_cap;
    }
    g_owned_textures[g_owned_texture_count++] = handle;
}

static bool Host_UntrackOwnedTexture(qhandle_t handle)
{
    for (size_t i = 0; i < g_owned_texture_count; ++i) {
        if (g_owned_textures[i] == handle) {
            g_owned_textures[i] = g_owned_textures[--g_owned_texture_count];
            return true;
        }
    }
    return false;
}

static uint32_t Host_CreateTexture(const uint8_t *rgba, int w, int h)
{
    if (!rgba || w <= 0 || h <= 0) return 0;
    char name[64];
    Q_snprintf(name, sizeof(name), "**rml_tex_%u**", ++g_tex_seq);
    qhandle_t handle = R_RegisterRawImage(
        name, w, h, (byte *)rgba, IT_PIC,
        (imageflags_t)(IF_PERMANENT | IF_NOSCRAP | IF_NO_COLOR_ADJUST | IF_EXACT | IF_LINEAR));
    Host_TrackOwnedTexture(handle);
    return (uint32_t)handle;
}

static bool Host_ReadPngHeaderSize(const uint8_t *png_data, size_t png_size, int *out_w, int *out_h)
{
    static const uint8_t kPngSig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    if (!png_data || png_size < 24u) return false;
    if (memcmp(png_data, kPngSig, 8u) != 0) return false;
    if (memcmp(png_data + 12u, "IHDR", 4u) != 0) return false;
    uint32_t w = ((uint32_t)png_data[16] << 24) | ((uint32_t)png_data[17] << 16) |
                 ((uint32_t)png_data[18] << 8)  | (uint32_t)png_data[19];
    uint32_t h = ((uint32_t)png_data[20] << 24) | ((uint32_t)png_data[21] << 16) |
                 ((uint32_t)png_data[22] << 8)  | (uint32_t)png_data[23];
    if (w == 0u || h == 0u || w > 4096u || h > 4096u) return false;
    if (out_w) *out_w = (int)w;
    if (out_h) *out_h = (int)h;
    return true;
}

static void Host_Premultiply(byte *rgba, int pw, int ph)
{
    /* Premultiply RGB by Alpha so R_UI_BLEND_PREMUL renders halo-free edges */
    size_t total_px = (size_t)pw * (size_t)ph;
    byte *px = rgba;
    for (size_t i = 0; i < total_px; ++i, px += 4) {
        unsigned a = px[3];
        if (a == 0u) {
            px[0] = px[1] = px[2] = 0u;
        } else if (a < 255u) {
            px[0] = (byte)((px[0] * a + 127u) / 255u);
            px[1] = (byte)((px[1] * a + 127u) / 255u);
            px[2] = (byte)((px[2] * a + 127u) / 255u);
        }
    }
}

#if USE_PNG
typedef struct {
    const uint8_t *data;
    size_t         size;
    size_t         pos;
} rml_png_mem_t;

static void Host_PngReadMem(png_structp png_ptr, png_bytep out, png_size_t len)
{
    rml_png_mem_t *src = (rml_png_mem_t *)png_get_io_ptr(png_ptr);
    if (!src || src->pos + len > src->size) {
        png_error(png_ptr, "PNG buffer truncated");
        return;
    }
    memcpy(out, src->data + src->pos, len);
    src->pos += len;
}

static bool Host_DecodePngPremulRGBA(const uint8_t *png_data, size_t png_size,
                                     byte **out_rgba, int *out_w, int *out_h)
{
    if (!png_data || png_size < 24u || !out_rgba || !out_w || !out_h)
        return false;
    if (png_sig_cmp((png_const_bytep)png_data, 0, 8) != 0)
        return false;

    png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr) return false;
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        png_destroy_read_struct(&png_ptr, NULL, NULL);
        return false;
    }

    byte *volatile rgba = NULL;
    png_bytep *volatile rows = NULL;
    if (setjmp(png_jmpbuf(png_ptr))) {
        if (rows) Z_Free((void *)rows);
        if (rgba) Z_Free((void *)rgba);
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return false;
    }

    rml_png_mem_t mem = { png_data, png_size, 0 };
    png_set_read_fn(png_ptr, &mem, Host_PngReadMem);
    png_read_info(png_ptr, info_ptr);

    png_uint_32 pw = png_get_image_width(png_ptr, info_ptr);
    png_uint_32 ph = png_get_image_height(png_ptr, info_ptr);
    int color_type = png_get_color_type(png_ptr, info_ptr);
    int bit_depth  = png_get_bit_depth(png_ptr, info_ptr);
    if (pw == 0u || ph == 0u || pw > 2048u || ph > 2048u) {
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return false;
    }

    if (bit_depth == 16)
        png_set_strip_16(png_ptr);
    if (color_type == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(png_ptr);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
        png_set_expand_gray_1_2_4_to_8(png_ptr);
    if (png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS))
        png_set_tRNS_to_alpha(png_ptr);
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png_ptr);
    if (color_type == PNG_COLOR_TYPE_RGB || color_type == PNG_COLOR_TYPE_GRAY ||
        color_type == PNG_COLOR_TYPE_PALETTE)
        png_set_filler(png_ptr, 0xFF, PNG_FILLER_AFTER);
    png_read_update_info(png_ptr, info_ptr);

    size_t rowbytes = (size_t)pw * 4u;
    rgba = Z_TagMalloc(rowbytes * (size_t)ph, TAG_UI);
    rows = Z_TagMalloc(sizeof(png_bytep) * (size_t)ph, TAG_UI);
    if (!rgba || !rows) {
        if (rows) Z_Free((void *)rows);
        if (rgba) Z_Free((void *)rgba);
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return false;
    }
    for (png_uint_32 y = 0; y < ph; ++y)
        rows[y] = rgba + (size_t)y * rowbytes;

    png_read_image(png_ptr, rows);
    png_read_end(png_ptr, NULL);
    Z_Free((void *)rows);
    rows = NULL;
    png_destroy_read_struct(&png_ptr, &info_ptr, NULL);

    Host_Premultiply(rgba, pw, ph);

    *out_rgba = rgba;
    *out_w = (int)pw;
    *out_h = (int)ph;
    return true;
}
#endif

// Use the installed plaque, keeping ui/logo.png overrides and the embedded
// logo fallback. Use the same dimensions as the classic renderer.
static qhandle_t Host_CareerPlaque(int *out_w, int *out_h)
{
    if (!Com_GameIsGravityBone()) return 0;
    qhandle_t pic = R_RegisterImage("/pics/m_main_plaque.tga", IT_PIC,
        IF_PERMANENT | IF_OPTIONAL | IF_NO_COLOR_ADJUST | IF_LINEAR);
    if (pic) R_GetPicSize(out_w, out_h, pic);
    return pic;
}

// RmlUi blends premultiplied textures. Preserve the alpha channel in the
// installed lettering instead of sharing the classic straight-alpha handle.
static byte *Host_DecodeCareerArt(const char *path, int *w, int *h)
{
    void *raw = NULL;
    int len = FS_LoadFile(path, &raw);
    byte *rgba = NULL;
    if (len > 0 && R_ImageCodec_DecodeMemory(raw, (size_t)len, COM_FileExtension(path), w, h, &rgba, NULL))
        Host_Premultiply(rgba, *w, *h);
    if (raw) FS_FreeFile(raw);
    return rgba;
}

static bool Host_GetGameLogoSize(int *out_w, int *out_h)
{
#if USE_PNG
    void *vfs_buf = NULL;
    int vfs_len = FS_LoadFile("ui/logo.png", &vfs_buf);
    if (vfs_buf && vfs_len >= 24) {
        bool ok = Host_ReadPngHeaderSize((const uint8_t *)vfs_buf, (size_t)vfs_len, out_w, out_h);
        FS_FreeFile(vfs_buf);
        if (ok) return true;
    } else if (vfs_buf) {
        FS_FreeFile(vfs_buf);
    }

    if (Host_CareerPlaque(out_w, out_h)) return true;
    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    const uint8_t *png_data = NULL;
    size_t png_size = 0;
    if (prof && prof->key && RmlLogos_Find(prof->key, &png_data, &png_size)) {
        return Host_ReadPngHeaderSize(png_data, png_size, out_w, out_h);
    }
    return false;
#else
    return Host_CareerPlaque(out_w, out_h) != 0;
#endif
}

static uint32_t Host_LoadTexture(const char *source, int *out_w, int *out_h)
{
    if (!source || !*source) return 0;

    /* Bespoke theme material textures ("themetex://<family>/<slot>") — checks VFS
     * ui/theme_<slot>.png override first, then decodes embedded family PNG via libpng. */
    if (!Q_strncasecmp(source, "themetex://", 11)) {
#if USE_PNG
        const char *rest = source + 11;
        const char *slash = strchr(rest, '/');
        if (!slash || slash == rest || !slash[1]) return 0;

        char family[32];
        char slot[32];
        size_t flen = (size_t)(slash - rest);
        if (flen >= sizeof(family)) flen = sizeof(family) - 1;
        memcpy(family, rest, flen);
        family[flen] = '\0';
        Q_strlcpy(slot, slash + 1, sizeof(slot));
        for (char *p = family; *p; ++p) *p = Q_tolower(*p);
        for (char *p = slot; *p; ++p) *p = Q_tolower(*p);

        byte *rgba = NULL;
        int w = 0, h = 0;

        /* Allow safe VFS mod/user override (ui/theme_conback.png, ui/theme_plate.png, ui/theme_bar.png) */
        if (!strcmp(slot, "conback") || !strcmp(slot, "plate") || !strcmp(slot, "bar")) {
            char vpath[64];
            Q_snprintf(vpath, sizeof(vpath), "ui/theme_%s.png", slot);
            void *vfs_buf = NULL;
            int vfs_len = FS_LoadFile(vpath, &vfs_buf);
            if (vfs_buf && vfs_len >= 24) {
                Host_DecodePngPremulRGBA((const uint8_t *)vfs_buf, (size_t)vfs_len, &rgba, &w, &h);
            }
            if (vfs_buf) FS_FreeFile(vfs_buf);
        }

        if (!rgba) {
            const uint8_t *png_data = NULL;
            size_t png_size = 0;
            if (RmlThemes_Find(family, slot, &png_data, &png_size)) {
                Host_DecodePngPremulRGBA(png_data, png_size, &rgba, &w, &h);
            }
        }
        if (!rgba) return 0;

        char name[64];
        Q_snprintf(name, sizeof(name), "**rml_theme_%u**", ++g_tex_seq);
        qhandle_t handle = R_RegisterRawImage(
            name, w, h, rgba, IT_PIC,
            (imageflags_t)(IF_PERMANENT | IF_NOSCRAP | IF_NO_COLOR_ADJUST | IF_EXACT | IF_LINEAR));
        Z_Free(rgba);
        if (!handle) return 0;
        Host_TrackOwnedTexture(handle);
        if (out_w) *out_w = w;
        if (out_h) *out_h = h;
        return (uint32_t)handle;
#else
        return 0;
#endif
    }

    const char *path = source;
    while (*path == '/' || *path == '\\')
        path++;
    if (!*path) return 0;

    const bool logo = !Q_strncasecmp(source, "logo://", 7);
    const bool career_art = Com_GameIsBlendo() &&
        (!Q_strncasecmp(path, "pics/m_main_", 12) || !Q_strncasecmp(path, "pics/m_banner_", 14) ||
         !Q_strncasecmp(path, "pics/c_", 7) || !Q_stricmp(path, "pics/quit.tga") ||
         !Q_stricmp(path, "pics/quit2.png") || !Q_stricmp(path, "pics/vignette.png")) &&
        (!COM_CompareExtension(path, ".tga") || !COM_CompareExtension(path, ".png"));
    if (logo || career_art) {
        byte *rgba = NULL;
        int w = 0, h = 0;
#if USE_PNG
        void *vfs_buf = NULL;
        int vfs_len = logo ? FS_LoadFile("ui/logo.png", &vfs_buf) : 0;
        if (vfs_buf && vfs_len >= 24) {
            Host_DecodePngPremulRGBA((const uint8_t *)vfs_buf, (size_t)vfs_len, &rgba, &w, &h);
        }
        if (vfs_buf) FS_FreeFile(vfs_buf);
#endif
        if (!rgba && logo && Com_GameIsGravityBone())
            rgba = Host_DecodeCareerArt("pics/m_main_plaque.tga", &w, &h);
        if (!rgba && career_art) {
            // The two games share the bitmap names but ship different formats.
            char art[MAX_QPATH];
            if (Q_strlcpy(art, path, sizeof(art)) >= sizeof(art))
                return 0;
            if (Com_GameIsTFOL() && !COM_CompareExtension(art, ".tga"))
                memcpy(COM_FileExtension(art), ".png", sizeof(".png"));
            rgba = Host_DecodeCareerArt(art, &w, &h);
            if (!rgba && Com_GameIsTFOL() && !Q_stricmp(path, "pics/m_main_bg.png"))
                rgba = Host_DecodeCareerArt("pics/m_main_bg.jpg", &w, &h);
        }
#if USE_PNG
        if (!rgba && logo) {
            const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
            const uint8_t *png_data = NULL;
            size_t png_size = 0;
            if (prof && prof->key && RmlLogos_Find(prof->key, &png_data, &png_size)) {
                Host_DecodePngPremulRGBA(png_data, png_size, &rgba, &w, &h);
            }
        }
#endif
        if (!rgba) return 0;

        char name[64];
        Q_snprintf(name, sizeof(name), "**rml_logo_%u**", ++g_tex_seq);
        qhandle_t handle = R_RegisterRawImage(
            name, w, h, rgba, IT_PIC,
            (imageflags_t)(IF_PERMANENT | IF_NOSCRAP | IF_NO_COLOR_ADJUST | IF_EXACT | IF_LINEAR));
        Z_Free(rgba);
        if (!handle) return 0;
        Host_TrackOwnedTexture(handle);
        if (out_w) *out_w = w;
        if (out_h) *out_h = h;
        return (uint32_t)handle;
    }

    /* Platform avatar texture ("avatar://<uint64_account_id>") via optional platform provider */
    if (!Q_strncasecmp(source, "avatar://", 9)) {
        uint64_t acct = (uint64_t)strtoull(source + 9, NULL, 10);
        if (acct == 0ull || !Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_AVATARS)) {
            return 0;
        }
        uint32_t aw = 0u, ah = 0u, req = 0u;
        fntech2_online_result_t rc = Online_GetAvatarRgba(
            acct, FNTECH2_ONLINE_AVATAR_MEDIUM, NULL, 0u, &aw, &ah, &req);
        if ((rc != FNTECH2_ONLINE_RESULT_OK && rc != FNTECH2_ONLINE_RESULT_BUFFER_TOO_SMALL) ||
            req == 0u || req > (512u * 512u * 4u) || aw == 0u || ah == 0u) {
            return 0;
        }
        byte *rgba = Z_TagMalloc(req, TAG_UI);
        if (!rgba) return 0;
        if (Online_GetAvatarRgba(acct, FNTECH2_ONLINE_AVATAR_MEDIUM, rgba, req, &aw, &ah, &req) != FNTECH2_ONLINE_RESULT_OK) {
            Z_Free(rgba);
            return 0;
        }
        size_t total_px = (size_t)aw * (size_t)ah;
        byte *px = rgba;
        for (size_t i = 0; i < total_px; ++i, px += 4) {
            unsigned a = px[3];
            if (a == 0u) {
                px[0] = px[1] = px[2] = 0u;
            } else if (a < 255u) {
                px[0] = (byte)((px[0] * a + 127u) / 255u);
                px[1] = (byte)((px[1] * a + 127u) / 255u);
                px[2] = (byte)((px[2] * a + 127u) / 255u);
            }
        }
        char name[64];
        Q_snprintf(name, sizeof(name), "**rml_avatar_%u**", ++g_tex_seq);
        qhandle_t handle = R_RegisterRawImage(
            name, (int)aw, (int)ah, rgba, IT_PIC,
            (imageflags_t)(IF_PERMANENT | IF_NOSCRAP | IF_NO_COLOR_ADJUST | IF_EXACT | IF_LINEAR));
        Z_Free(rgba);
        if (!handle) return 0;
        Host_TrackOwnedTexture(handle);
        if (out_w) *out_w = (int)aw;
        if (out_h) *out_h = (int)ah;
        return (uint32_t)handle;
    }

    /* Faithful remastered per-profile brand emblem ("emblem://profile[/<mode>]" or
     * "emblem://engine") rendered at native 128x128 from Com_GameIcon_RenderRGBA()
     * with premultiplied alpha for crisp anti-aliased edges in RmlUi. */
    if (!Q_strncasecmp(source, "emblem://", 9)) {
        enum { EMBLEM_PX = 128 };
        byte *rgba = Z_TagMalloc((size_t)EMBLEM_PX * EMBLEM_PX * 4u, TAG_UI);
        if (!rgba) return 0;
        const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
        const char *target = source + 9;
        int mode = cl_gameIcon ? Q_clip(cl_gameIcon->integer, 0, 2) : FNTECH2_ICON_MODE_BUILTIN;
        if (!Q_stricmp(target, "engine")) {
            mode = FNTECH2_ICON_MODE_ENGINE;
        } else if (!Q_strncasecmp(target, "profile/", 8)) {
            mode = Q_clip(Q_atoi(target + 8), 0, 2);
        }
        const char *install_dir = (mode == FNTECH2_ICON_MODE_INSTALL && sys_basedir && sys_basedir->string[0])
                                      ? sys_basedir->string
                                      : NULL;
        fntech2_game_icon_source_t src = Com_GameIcon_RenderRGBA(prof, mode, install_dir, EMBLEM_PX, rgba);
        qhandle_t handle = 0;
        if (src != FNTECH2_ICON_SRC_NONE) {
            const size_t npx = (size_t)EMBLEM_PX * (size_t)EMBLEM_PX;
            for (size_t i = 0; i < npx; ++i) {
                unsigned a = rgba[i * 4 + 3];
                rgba[i * 4 + 0] = (byte)((rgba[i * 4 + 0] * a + 127u) / 255u);
                rgba[i * 4 + 1] = (byte)((rgba[i * 4 + 1] * a + 127u) / 255u);
                rgba[i * 4 + 2] = (byte)((rgba[i * 4 + 2] * a + 127u) / 255u);
            }
            char name[64];
            Q_snprintf(name, sizeof(name), "**rml_emblem_%u**", ++g_tex_seq);
            handle = R_RegisterRawImage(
                name, EMBLEM_PX, EMBLEM_PX, rgba, IT_PIC,
                (imageflags_t)(IF_PERMANENT | IF_NOSCRAP | IF_NO_COLOR_ADJUST | IF_EXACT | IF_LINEAR));
            Host_TrackOwnedTexture(handle);
        }
        Z_Free(rgba);
        if (!handle) return 0;
        if (out_w) *out_w = EMBLEM_PX;
        if (out_h) *out_h = EMBLEM_PX;
        return (uint32_t)handle;
    }

    /* RmlUi passes VFS-root paths such as "levelshots/base1.jpg" (after stripping
     * any leading slash during URL resolution).  Try VFS-root ("/<path>") first
     * for paths containing a directory separator, then fall back to IT_PIC's
     * default "pics/<path>" lookup. */
    imageflags_t flags = (imageflags_t)(IF_PERMANENT | IF_OPTIONAL | IF_NO_COLOR_ADJUST | IF_LINEAR);
    qhandle_t handle = 0;
    if (strchr(path, '/') || strchr(path, '\\')) {
        char rooted[MAX_QPATH + 2];
        if (Q_snprintf(rooted, sizeof(rooted), "/%s", path) < sizeof(rooted))
            handle = R_RegisterImage(rooted, IT_PIC, flags);
    }
    if (!handle)
        handle = R_RegisterImage(path, IT_PIC, flags);
    if (!handle) return 0;
    int w = 0, h = 0;
    R_GetPicSize(&w, &h, handle);
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return (uint32_t)handle;
}

static void Host_ReleaseTexture(uint32_t tex)
{
    if (tex && Host_UntrackOwnedTexture((qhandle_t)tex))
        R_UnregisterImage((qhandle_t)tex);
}

static void Host_RenderSdfPanel(float x, float y, float w, float h,
                                float radius, float border_width,
                                uint32_t fill_rgba, uint32_t border_rgba, uint32_t glow_rgba,
                                const rml_bridge_rect_t *scissor)
{
    r_ui_sdf_panel_t panel = {
        .x = x, .y = y, .w = w, .h = h,
        .radius = radius, .border_width = border_width,
        .fill_rgba = fill_rgba, .border_rgba = border_rgba, .glow_rgba = glow_rgba,
    };
    clipRect_t clip;
    const clipRect_t *clip_p = NULL;
    if (scissor) {
        clip.left = scissor->left; clip.top = scissor->top;
        clip.right = scissor->right; clip.bottom = scissor->bottom;
        clip_p = &clip;
    }
    R_UI_DrawRoundedRectSDF(&panel, clip_p);
}

static uint32_t Host_PushLayer(const rml_bridge_rect_t *scissor)
{
    clipRect_t clip;
    const clipRect_t *clip_p = NULL;
    if (scissor) {
        clip.left = scissor->left; clip.top = scissor->top;
        clip.right = scissor->right; clip.bottom = scissor->bottom;
        clip_p = &clip;
    }
    return R_UI_PushLayer(clip_p);
}

static void Host_CompositeLayer(uint32_t src_layer, uint32_t dst_layer,
                                bool replace_blend, float opacity,
                                const rml_bridge_rect_t *scissor)
{
    clipRect_t clip;
    const clipRect_t *clip_p = NULL;
    if (scissor) {
        clip.left = scissor->left; clip.top = scissor->top;
        clip.right = scissor->right; clip.bottom = scissor->bottom;
        clip_p = &clip;
    }
    R_UI_CompositeLayer(src_layer, dst_layer,
                        replace_blend ? R_UI_BLEND_REPLACE : R_UI_BLEND_PREMUL,
                        opacity, clip_p);
}

static void Host_PopLayer(void)
{
    R_UI_PopLayer();
}

typedef struct {
    void (*fn)(void *ctx);
    void *ctx;
} rml_async_req_t;

static void Host_AsyncWorkCb(void *arg)
{
    rml_async_req_t *req = (rml_async_req_t *)arg;
    if (req && req->fn)
        req->fn(req->ctx);
}

static void Host_AsyncDoneCb(void *arg)
{
    Z_Free(arg);
}

static bool Host_QueueAsyncWork(void (*fn)(void *ctx), void *ctx)
{
    if (!fn)
        return false;
    rml_async_req_t *req = Z_TagMalloc(sizeof(*req), TAG_UI);
    req->fn = fn;
    req->ctx = ctx;
    asyncwork_t work = {
        .work_cb = Host_AsyncWorkCb,
        .done_cb = Host_AsyncDoneCb,
        .cb_arg = req,
    };
    Com_QueueAsyncWork(&work);
    return true;
}

static void Host_EmitMapEntry(const char *bsp, const char *fallback_title,
                              void (*sink)(const char *title, const char *bsp,
                                           const char *types, const char *levelshot, void *ctx),
                              void *ctx)
{
    const arena_info_t *arena = Arena_FindByMap(bsp);
    const char *title = (arena && arena->longname[0]) ? arena->longname
                        : (fallback_title && fallback_title[0] ? fallback_title : bsp);
    char types[32] = "";
    if (arena && arena->types)
        Arena_FormatTypes(arena->types, types, sizeof(types));

    char levelshot[MAX_QPATH] = "";
    char ls_rel[MAX_QPATH] = "";
    if (Arena_FindLevelshot(bsp, ls_rel, sizeof(ls_rel)))
        Q_snprintf(levelshot, sizeof(levelshot), "/%s", ls_rel);

    sink(title, bsp, types, levelshot, ctx);
}

static void Host_EnumMaps(void (*sink)(const char *title, const char *bsp,
                                       const char *types, const char *levelshot, void *ctx), void *ctx)
{
    if (!sink) return;

    Arena_Reload();

    const mapdb_t *db = MapDB_Get();
    if (db && db->num_maps > 0) {
        for (size_t i = 0; i < db->num_maps; ++i) {
            const mapdb_map_t *m = &db->maps[i];
            if (!m->bsp[0]) continue;
            Host_EmitMapEntry(m->bsp, m->title, sink, ctx);
        }
    }

    int count = 0;
    void **list = FS_ListFiles("maps", ".bsp", FS_SEARCH_STRIPEXT, &count);
    if (list) {
        for (int i = 0; i < count; ++i) {
            const char *name = (const char *)list[i];
            if (!name || !*name) continue;
            bool in_db = false;
            if (db && db->maps) {
                for (size_t j = 0; j < db->num_maps; ++j) {
                    if (!Q_stricmp(db->maps[j].bsp, name)) {
                        in_db = true;
                        break;
                    }
                }
            }
            if (!in_db)
                Host_EmitMapEntry(name, name, sink, ctx);
        }
        FS_FreeList(list);
    }
}

static void Host_EnumEpisodes(void (*sink)(const char *id, const char *name,
                                           const char *command, bool needs_skill, void *ctx), void *ctx)
{
    if (!sink) return;
    const mapdb_t *db = MapDB_Get();
    /* Official multi-episode databases (e.g. Q2RE mapdb.json with 5 campaigns) win outright.
     * When MapDB only holds a single generic entry for Q1 or Hexen II, synthesize the full
     * official Episodes / Hubs list from VFS maps so players can jump straight into any episode. */
    bool prefer_synth_q1_h2 = (Com_GameIsQ1() || (Com_GameIsHexen2() && !Com_GameIsHexenWorld())) &&
                              (!db || db->num_episodes <= 1);
    if (db && db->num_episodes > 0 && !prefer_synth_q1_h2) {
        for (size_t i = 0; i < db->num_episodes; ++i) {
            const mapdb_episode_t *ep = &db->episodes[i];
            if (!ep->name[0] || !ep->command[0]) continue;
            sink(ep->id, ep->name, ep->command, ep->needsSkillSelect, ctx);
        }
        return;
    }

    /* Synthesize standard official campaign episodes when maps exist in VFS (Q1/Q2/Hexen II) */
    int emitted = 0;
    if (Com_GameIsQ1()) {
        static const struct { const char *id; const char *name; const char *bsp; } kQ1Eps[] = {
            { "start", "Start Hall (Hub)",              "start" },
            { "e1",    "Ep. 1: Dimension of the Doomed", "e1m1" },
            { "e2",    "Ep. 2: Realm of Black Magic",    "e2m1" },
            { "e3",    "Ep. 3: The Netherworld",         "e3m1" },
            { "e4",    "Ep. 4: The Elder World",         "e4m1" },
        };
        for (size_t i = 0; i < q_countof(kQ1Eps); ++i) {
            char vpath[MAX_QPATH];
            Q_snprintf(vpath, sizeof(vpath), "maps/%s.bsp", kQ1Eps[i].bsp);
            if (FS_FileExists(vpath)) {
                char cmd[64];
                Q_snprintf(cmd, sizeof(cmd), "map %s", kQ1Eps[i].bsp);
                sink(kQ1Eps[i].id, kQ1Eps[i].name, cmd, true, ctx);
                emitted++;
            }
        }
    } else if (Com_GameIsHexen2() && !Com_GameIsHexenWorld()) {
        static const struct { const char *id; const char *name; const char *bsp; } kH2Eps[] = {
            { "h1", "Hub 1: Blackmarsh",     "demo1" },
            { "h2", "Hub 2: Mazaera",        "meso2" },
            { "h3", "Hub 3: Thysis",         "egypt4" },
            { "h4", "Hub 4: Septimus",       "romeric1" },
            { "h5", "Hub 5: Eidolon's Lair", "cath" },
            { "po", "Portal of Praevus",     "keep1" },
        };
        for (size_t i = 0; i < q_countof(kH2Eps); ++i) {
            char vpath[MAX_QPATH];
            Q_snprintf(vpath, sizeof(vpath), "maps/%s.bsp", kH2Eps[i].bsp);
            if (FS_FileExists(vpath)) {
                char cmd[64];
                Q_snprintf(cmd, sizeof(cmd), "map %s", kH2Eps[i].bsp);
                sink(kH2Eps[i].id, kH2Eps[i].name, cmd, true, ctx);
                emitted++;
            }
        }
    } else if (FS_FileExists("maps/base1.bsp")) {
        sink("baseq2", "Quake II: Operation Alien Overlord", "newgame", true, ctx);
        emitted++;
    }

    if (emitted == 0 && db && db->num_episodes > 0) {
        for (size_t i = 0; i < db->num_episodes; ++i) {
            const mapdb_episode_t *ep = &db->episodes[i];
            if (!ep->name[0] || !ep->command[0]) continue;
            sink(ep->id, ep->name, ep->command, ep->needsSkillSelect, ctx);
        }
    }
}

static void Host_GetDemoStatus(bool *out_recording, bool *out_playing, bool *out_paused)
{
    bool rec = false, play = false, paused = false;
    if (Com_GameUsesQ1Runtime()) {
        rec = q1_cls.demorecording;
        play = q1_cls.demoplayback;
        paused = q1_cls.demo_paused;
    } else {
        rec = (cls.demo.recording != 0);
        play = (cls.demo.playback != 0);
        paused = cls.demo.paused;
    }
    if (out_recording) *out_recording = rec;
    if (out_playing)   *out_playing = play;
    if (out_paused)    *out_paused = paused;
}

static void Host_GetKeyBindings(const char *cmd, char *primary_out, size_t primary_sz,
                                char *secondary_out, size_t secondary_sz)
{
    if (primary_out && primary_sz > 0) primary_out[0] = '\0';
    if (secondary_out && secondary_sz > 0) secondary_out[0] = '\0';
    if (!cmd || !cmd[0]) return;

    int found = 0;
    int k = Key_EnumBindings(0, cmd);
    while (k != -1 && found < 2) {
        const char *name = Key_KeynumToString(k);
        if (name && name[0]) {
            if (found == 0 && primary_out && primary_sz > 0) {
                Q_strlcpy(primary_out, name, primary_sz);
            } else if (found == 1 && secondary_out && secondary_sz > 0) {
                Q_strlcpy(secondary_out, name, secondary_sz);
            }
            found++;
        }
        k = Key_EnumBindings(k + 1, cmd);
    }
}

static void Host_BindKeyNum(int engine_key, const char *cmd)
{
    if (engine_key <= 0 || engine_key >= K_MAX_KEYS || !cmd || !cmd[0])
        return;
    /* Keep at most 2 bindings per command (evict oldest if a 3rd would be added) */
    int first = Key_EnumBindings(0, cmd);
    int second = (first != -1) ? Key_EnumBindings(first + 1, cmd) : -1;
    if (first != -1 && second != -1 && first != engine_key && second != engine_key) {
        Key_SetBinding(first, NULL);
    }
    Key_SetBinding(engine_key, cmd);
}

static void Host_UnbindCmd(const char *cmd)
{
    if (!cmd || !cmd[0]) return;
    int k = Key_EnumBindings(0, cmd);
    while (k != -1) {
        Key_SetBinding(k, NULL);
        k = Key_EnumBindings(k + 1, cmd);
    }
}

static const char *Host_KeynumToName(int engine_key)
{
    if (engine_key <= 0 || engine_key >= K_MAX_KEYS)
        return "";
    return Key_KeynumToString(engine_key);
}

static const char *Host_GetKeyBindingCmd(int engine_key)
{
    if (engine_key <= 0 || engine_key >= K_MAX_KEYS)
        return "";
    const char *b = Key_GetBindingForKey(engine_key);
    return b ? b : "";
}

static void Host_ResetDefaultBinds(void)
{
    if (FS_FileExists("default.cfg")) {
        Cbuf_AddText(&cmd_buffer, "exec default.cfg\n");
    } else {
        Cbuf_AddText(&cmd_buffer,
            "bind w +forward; bind s +back; bind a +moveleft; bind d +moveright; "
            "bind SPACE +moveup; bind c +movedown; bind SHIFT +speed; "
            "bind MOUSE1 +attack; bind MOUSE2 +attack2; bind e +use; "
            "bind MWHEELUP weapprev; bind MWHEELDOWN weapnext; "
            "bind TAB score; bind t messagemode; bind F6 quicksave; bind F9 quickload\n");
    }
    Key_ApplyDefaultUtilityBinds();
}

static void Host_EnumSaves(void (*sink)(const char *slot, const char *label, const char *comment,
                                        bool occupied, bool writable, bool deletable, void *ctx), void *ctx)
{
    if (!sink) return;

    save_ui_snapshot_t snap;
    bool ready = SaveUI_GetSnapshot(&snap);
    g_last_save_gen = snap.generation;

    if ((!ready && snap.count == 0) || (snap.scanning && Com_GameIsBlendo())) {
        sink("...", "Scanning...", "Scanning save directory...", false, false, false, ctx);
        return;
    }

    for (int i = 0; i < snap.count; ++i) {
        const save_ui_entry_t *e = &snap.entries[i];
        const char *comment = e->occupied ? e->comment : "Empty";
        sink(e->slot, e->label[0] ? e->label : e->slot, comment,
             e->occupied, e->writable, e->deletable, ctx);
    }
}

static void Host_EnumDisplays(void (*sink)(int index, const char *label, void *ctx), void *ctx)
{
    if (!sink) return;

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int count = VID_GetDisplays(displays, VID_MAX_DISPLAYS);
    if (count <= 0) {
        sink(0, "Display 1 (Primary)", ctx);
        return;
    }

    for (int i = 0; i < count; ++i) {
        char label[128];
        int w = displays[i].width;
        int h = displays[i].height;
        int hz = displays[i].refresh_rate;
        const char *name = displays[i].name[0] ? displays[i].name : "Display";
        if (strncmp(name, "\\\\.\\", 4) == 0 && name[4]) {
            name += 4;
        }
        const char *hdr = displays[i].hdr_enabled ? " [HDR]" : "";
        const char *pri = displays[i].primary ? " [Primary]" : "";
        if (w > 0 && h > 0 && hz > 0) {
            Q_snprintf(label, sizeof(label), "%d: %s (%dx%d@%dHz)%s%s",
                       i + 1, name, w, h, hz, hdr, pri);
        } else if (w > 0 && h > 0) {
            Q_snprintf(label, sizeof(label), "%d: %s (%dx%d)%s%s",
                       i + 1, name, w, h, hdr, pri);
        } else {
            Q_snprintf(label, sizeof(label), "%d: %s%s%s",
                       i + 1, name, hdr, pri);
        }
        sink(i, label, ctx);
    }
}

static void Host_EnumDemos(void (*sink)(const char *name, const char *ext, void *ctx), void *ctx)
{
    if (!sink) return;
    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    const fntech2_game_ui_spec_t *spec = Com_GameUI_SpecById(prof ? prof->id : FNTECH2_PROFILE_INVALID);
    const char *exts = (spec && spec->demo_exts && spec->demo_exts[0])
                       ? spec->demo_exts
                       : (Com_GameUsesQ1Runtime() ? ".dem" : ".dm2");

    char buf[64];
    Q_strlcpy(buf, exts, sizeof(buf));
    char *cursor = buf;
    while (cursor && *cursor) {
        char *sep = strchr(cursor, ';');
        if (sep) *sep = '\0';
        if (*cursor) {
            int count = 0;
            void **list = FS_ListFiles("demos", cursor, 0, &count);
            if (list) {
                for (int i = 0; i < count; ++i) {
                    const char *name = (const char *)list[i];
                    if (name && *name) {
                        sink(name, cursor, ctx);
                    }
                }
                FS_FreeList(list);
            }
        }
        cursor = sep ? (sep + 1) : NULL;
    }
}

static void Host_EnumMods(void (*sink)(const char *title, const char *dir, void *ctx), void *ctx)
{
    if (!sink) return;

    fs_mod_info_t *mods = NULL;
    int count = FS_ListMods(&mods);
    if (mods && count > 0) {
        const char *base = FS_BaseGame();
        for (int i = 0; i < count; ++i) {
            const char *dir = mods[i].is_base ? base : mods[i].dir;
            char label[128];
            if (!mods[i].is_base && mods[i].arch_note[0]) {
                Q_snprintf(label, sizeof(label), "%s [%s]", mods[i].title, mods[i].arch_note);
            } else {
                Q_strlcpy(label, mods[i].title, sizeof(label));
            }
            sink(label, dir, ctx);
        }
        FS_FreeMods(mods);
        return;
    }
    if (mods)
        FS_FreeMods(mods);

    const char *base = FS_BaseGame();
    sink(Com_GameIsHexenWorld() ? "HexenWorld (hw)"
         : Com_GameIsHexen2()   ? "Hexen II (data1)"
         : Com_GameIsQW()       ? "QuakeWorld (qw)"
         : Com_GameIsQ1()       ? "Quake (id1)"
                                : "Base Game", base, ctx);
}

static void Host_EnumPlayerModels(void (*sink)(const char *model, void *ctx), void *ctx)
{
    if (!sink || Com_GameUsesQ1Runtime()) return;
    if (!uis.numPlayerModels) {
        PlayerModel_Load();
    }
    for (int i = 0; i < uis.numPlayerModels; ++i) {
        if (uis.pmi[i].directory)
            sink(uis.pmi[i].directory, ctx);
    }
}

static void Host_EnumPlayerSkins(const char *model, void (*sink)(const char *skin, void *ctx), void *ctx)
{
    if (!sink || !model || Com_GameUsesQ1Runtime()) return;
    if (!uis.numPlayerModels) {
        PlayerModel_Load();
    }
    for (int i = 0; i < uis.numPlayerModels; ++i) {
        if (uis.pmi[i].directory && !Q_stricmp(uis.pmi[i].directory, model)) {
            for (int j = 0; j < uis.pmi[i].nskins; ++j) {
                if (uis.pmi[i].skindisplaynames[j])
                    sink(uis.pmi[i].skindisplaynames[j], ctx);
            }
            return;
        }
    }
}

static void Host_EnumAudioDevices(void (*sink)(const char *device_name, void *ctx), void *ctx)
{
    if (!sink) return;
    S_EnumOutputDevices(sink, ctx);
}

static void Host_EnumHrtfProfiles(void (*sink)(int index, const char *hrtf_name, void *ctx), void *ctx)
{
    if (!sink) return;
    S_EnumHrtfs(sink, ctx);
}

static bool Host_GetNowPlaying(char *out_buf, size_t buf_size, bool *out_paused)
{
    if (!out_buf || buf_size == 0)
        return false;

    char title[128];
    char fmt[16];
    bool paused = false;
    if (!OGG_GetNowPlaying(title, sizeof(title), fmt, sizeof(fmt), &paused, NULL)) {
        out_buf[0] = '\0';
        if (out_paused) *out_paused = false;
        return false;
    }

    if (fmt[0]) {
        Q_snprintf(out_buf, buf_size, "%s [%s]", title, fmt);
    } else {
        Q_strlcpy(out_buf, title, buf_size);
    }
    if (out_paused)
        *out_paused = paused;
    return true;
}

static void Host_EnumGamepads(void (*sink)(int index, const char *name, void *ctx), void *ctx)
{
    if (!sink) return;
    IN_Gamepad_EnumDevices(sink, ctx);
}

static bool Host_GetGamepadTelemetry(rml_bridge_gamepad_telemetry_t *out)
{
    if (!out) return false;
    in_gamepad_telemetry_t t;
    IN_Gamepad_GetTelemetry(&t);
    memset(out, 0, sizeof(*out));
    out->connected = t.connected;
    out->connected_count = t.connected_count;
    out->active_index = t.active_index;
    Q_strlcpy(out->active_name, t.active_name, sizeof(out->active_name));
    Q_strlcpy(out->prompt_family, t.prompt_family, sizeof(out->prompt_family));
    Q_strlcpy(out->battery_label, t.battery_label, sizeof(out->battery_label));
    out->has_gyro = t.has_gyro;
    out->has_accel = t.has_accel;
    out->has_trigger_rumble = t.has_trigger_rumble;
    out->has_led = t.has_led;
    out->gyro_active = t.gyro_active;
    out->gyro_calibrating = t.gyro_calibrating;
    out->gyro_calibrated = t.gyro_calibrated;
    out->gyro_cal_progress = t.gyro_cal_progress;
    out->gyro_stability_dps = t.gyro_stability_dps;
    out->gyro_yaw_dps = t.gyro_yaw_dps;
    out->gyro_pitch_dps = t.gyro_pitch_dps;
    out->left_x = t.left_x;
    out->left_y = t.left_y;
    out->right_x = t.right_x;
    out->right_y = t.right_y;
    out->left_trigger = t.left_trigger;
    out->right_trigger = t.right_trigger;
    out->deadzone_left = t.deadzone_left;
    out->deadzone_right = t.deadzone_right;
    out->outer_deadzone = t.outer_deadzone;
    out->buttons_mask = t.buttons_mask;
    memcpy(out->gyro_trace, t.gyro_trace, sizeof(out->gyro_trace));
    out->handover_count = t.handover_count;
    out->twin_echoes_ignored = t.twin_echoes_ignored;
    out->low_battery_warning = t.low_battery_warning;
    out->rumble_low = t.rumble_low;
    out->rumble_high = t.rumble_high;
    out->rumble_lt = t.rumble_lt;
    out->rumble_rt = t.rumble_rt;
    out->rumble_dampen = t.rumble_dampen;
    return true;
}

static void Host_GetStorageInfo(char *mode_out, size_t mode_sz,
                                char *cache_summary_out, size_t cache_sz,
                                void (*sink)(const rml_bridge_storage_row_t *row, void *ctx), void *ctx)
{
    fs_storage_paths_t paths;
    FS_Storage_GetActivePaths(&paths);

    if (mode_out && mode_sz > 0)
        Q_strlcpy(mode_out, FS_Storage_ModeName(paths.mode), mode_sz);

    fs_dir_usage_t cache_usage;
    FS_Storage_MeasureDir(paths.folders[FS_FOLDER_CACHE], &cache_usage, 4);
    if (cache_summary_out && cache_sz > 0) {
        char sz[32];
        FS_Storage_FormatBytes(cache_usage.bytes, sz, sizeof(sz));
        Q_snprintf(cache_summary_out, cache_sz, "%u cache file(s) (%s)", cache_usage.files, sz);
    }

    if (!sink)
        return;

    for (int i = 0; i < FS_FOLDER_COUNT; ++i) {
        rml_bridge_storage_row_t row;
        memset(&row, 0, sizeof(row));
        row.folder_index = i;
        Q_strlcpy(row.label, FS_Storage_FolderName((fs_managed_folder_t)i), sizeof(row.label));
        Q_strlcpy(row.path, paths.folders[i], sizeof(row.path));
        fs_dir_usage_t usage;
        if (i == FS_FOLDER_CACHE) {
            usage = cache_usage;
        } else {
            FS_Storage_MeasureDir(paths.folders[i], &usage, 4);
        }
        char sz[32];
        FS_Storage_FormatBytes(usage.bytes, sz, sizeof(sz));
        Q_snprintf(row.size_label, sizeof(row.size_label), "%u files · %s", usage.files, sz);
        sink(&row, ctx);
    }
}

static bool Host_OpenStorageFolder(int folder_index, char *status_out, size_t status_sz)
{
    return FS_Storage_OpenFolder((fs_managed_folder_t)folder_index, status_out, status_sz);
}

static bool Host_PickStorageFolder(const char *cvar_name, char *status_out, size_t status_sz)
{
    return FS_Storage_RequestFolderPicker(cvar_name, status_out, status_sz);
}

static bool Host_CleanStorageCaches(char *status_out, size_t status_sz)
{
    return FS_Storage_CleanCaches(NULL, NULL, status_out, status_sz);
}

static unsigned g_rml_srv_ping_sent_ms;

static void Host_RequestServerRefresh(void)
{
    if (Com_GameUsesQ1Runtime()) return;
    g_rml_srv_ping_sent_ms = com_eventTime;
    netadr_t broadcast;
    memset(&broadcast, 0, sizeof(broadcast));
    broadcast.type = NA_BROADCAST;
    broadcast.port = BigShort(NET_DefaultPort());
    CL_SendStatusRequest(&broadcast);

    for (int i = 0; i < 16; ++i) {
        cvar_t *v = Cvar_FindVar(va("adr%d", i));
        if (!v || !v->string[0]) continue;
        netadr_t adr;
        if (NET_StringToAdr(v->string, &adr, NET_DefaultPort())) {
            CL_SendStatusRequest(&adr);
        }
    }
}

static bool Host_HasScreenKeyboard(void)
{
    return (vid && vid->has_screen_keyboard_support) ? vid->has_screen_keyboard_support() : false;
}

static int Host_GetLastInputDevice(void)
{
    return (int)Key_GetLastInputDevice();
}

static bool Host_IsFullscreenCursorHidden(void)
{
    return ((r_config.flags & QVF_FULLSCREEN) != 0) && IN_IsPointerInWindow();
}

static void Host_ConGetState(rml_bridge_console_state_t *out)
{
    if (!out) return;
    con_retained_state_t st;
    Con_GetRetainedState(&st);
    memset(out, 0, sizeof(*out));
    out->text = st.text;
    out->cursor_pos = st.cursor_pos;
    out->sel_start = st.sel_start;
    out->sel_end = st.sel_end;
    out->overstrike = st.overstrike;
    out->remote_mode = st.remote_mode;
    out->open = st.open;
    out->current_height = st.current_height;
    out->dest_height = st.dest_height;
    out->smooth_display = st.smooth_display;
    out->display_line = st.display_line;
    out->total_lines = st.total_lines;
    out->log_generation = st.log_generation;
    out->has_download = st.has_download;
    out->download_percent = st.download_percent;
    Q_strlcpy(out->status_line, st.status_line, sizeof(out->status_line));
    Q_strlcpy(out->clock_str, st.clock_str, sizeof(out->clock_str));
    Q_strlcpy(out->version_str, st.version_str, sizeof(out->version_str));
    out->show_version = st.show_version;
    out->no_print = st.no_print;
    out->completion_popup = st.completion_popup;
    out->command_prefix = st.command_prefix;
    out->private_start = st.private_start;
    out->scroll_smooth = st.scroll_smooth;
    out->scroll_smooth_speed = st.scroll_smooth_speed;
    out->scroll_lines = st.scroll_lines;
    out->alpha = st.alpha;
}

static int Host_ConGetRawLineCount(void)
{
    return Con_GetRawLineCount();
}

static bool Host_ConGetRawLine(int index_from_oldest, rml_bridge_console_line_t *out)
{
    if (!out) return false;
    con_raw_line_view_t v;
    if (!Con_GetRawLine(index_from_oldest, &v)) return false;
    out->text = v.text;
    out->timestamp = v.timestamp;
    out->color = v.color;
    out->seq = v.seq;
    out->notify_alpha = v.notify_alpha;
    return true;
}

static int Host_ConGetNotifyLines(rml_bridge_console_line_t *out, int max_lines)
{
    if (!out || max_lines <= 0) return 0;
    con_raw_line_view_t views[8];
    int cap = min(max_lines, (int)q_countof(views));
    int n = Con_GetNotifyLines(views, cap);
    for (int i = 0; i < n; ++i) {
        out[i].text = views[i].text;
        out[i].timestamp = views[i].timestamp;
        out[i].color = views[i].color;
        out[i].seq = views[i].seq;
        out[i].notify_alpha = views[i].notify_alpha;
    }
    return n;
}

static void Host_ConSetEdit(const char *text, int cursor_pos, int sel_anchor)
{
    Con_SetEditState(text, cursor_pos, sel_anchor);
}

static void Host_ConSetCaret(int cursor_pos, int sel_anchor)
{
    Con_SetEditState(NULL, cursor_pos, sel_anchor);
}

static void Host_ConSubmit(void)
{
    Con_SubmitEditLine();
}

static void Host_ConClose(void)
{
    if (cls.state < ca_active && !(cls.key_dest & KEY_MENU) && !Com_GameIsUfoAI()) {
        UI_OpenMenu(UIMENU_MAIN);
    } else {
        Con_Close(true);
    }
}

static void Host_ConHistoryStep(int dir)
{
    Con_HistoryStep(dir);
}

static void Host_ConScrollBy(int delta_lines)
{
    Con_ScrollBy(delta_lines);
}

static void Host_ConScrollToFrac(float frac, int visible_rows)
{
    Con_ScrollToFraction(frac, visible_rows);
}

static void Host_ConScrollToEdge(bool to_bottom)
{
    Con_ScrollToEdge(to_bottom);
}

static void Host_ConClearLog(void)
{
    Con_ClearLog();
}

static void Host_ConInsertText(const char *text)
{
    Con_InsertTextAtCaret(text);
}

static void Host_ConPaste(void)
{
    Con_PasteClipboard();
}

static void Host_ConEnumCommands(void (*sink)(const char *name, void *ctx), void *ctx)
{
    if (!sink) return;
    genctx_t g;
    memset(&g, 0, sizeof(g));
    g.partial = "";
    g.length = 0;
    g.size = MAX_MATCHES;
    g.ignorecase = true;
    Cmd_Command_g(&g);
    for (int i = 0; i < g.count; ++i) {
        if (g.matches[i]) sink(g.matches[i], ctx);
        Z_Free(g.matches[i]);
    }
    Z_Free(g.matches);
}

static bool Host_ConCvarInfo(const cvar_t *v, rml_bridge_cvar_info_t *out)
{
    if (!v || !v->name || !v->name[0] || (v->flags & CVAR_WEAK))
        return false;
    memset(out, 0, sizeof(*out));
    out->name = v->name;
    out->flags = (uint32_t)v->flags;
    out->is_private = Console_PrivateCvar(v);
    if (out->is_private) {
        out->value = "<redacted>";
        out->default_value = "";
    } else {
        out->value = v->string ? v->string : "";
        out->default_value = v->default_string ? v->default_string : "";
        out->modified = strcmp(out->value, out->default_value) != 0;
        out->default_generator = !(v->flags & CVAR_ROM) && v->generator == Cvar_Default_g;
    }
    return true;
}

static void Host_ConEnumCvars(void (*sink)(const rml_bridge_cvar_info_t *info, void *ctx), void *ctx)
{
    if (!sink) return;
    for (cvar_t *v = cvar_vars; v; v = v->next) {
        rml_bridge_cvar_info_t info;
        if (Host_ConCvarInfo(v, &info)) sink(&info, ctx);
    }
}

static bool Host_ConFindCvar(const char *name, rml_bridge_cvar_info_t *out)
{
    return name && *name && out && Host_ConCvarInfo(Cvar_FindVar(name), out);
}

static void Host_ConEnumAliases(void (*sink)(const char *name, void *ctx), void *ctx)
{
    if (!sink) return;
    genctx_t g;
    memset(&g, 0, sizeof(g));
    g.partial = "";
    g.length = 0;
    g.size = MAX_MATCHES;
    g.ignorecase = true;
    Cmd_Alias_g(&g);
    for (int i = 0; i < g.count; ++i) {
        if (g.matches[i]) sink(g.matches[i], ctx);
        Z_Free(g.matches[i]);
    }
    Z_Free(g.matches);
}

static void Host_ConEnumArgCompletions(const char *cmd_line, int cursor_offset, bool *strip_quotes,
                                       void (*sink)(const char *match, void *ctx), void *ctx)
{
    if (!cmd_line || !sink) return;

    genctx_t g = { 0 };
    g.size = MAX_MATCHES;
    g.ignorecase = true;
    Prompt_GenerateArguments(&g, cmd_line, Completion_Span(cmd_line, cursor_offset), true);
    *strip_quotes = g.stripquotes;

    for (int i = 0; i < g.count; ++i) {
        if (g.matches[i]) sink(g.matches[i], ctx);
        Z_Free(g.matches[i]);
    }
    Z_Free(g.matches);
}

static void Host_OnlineEventObserver(const fntech2_online_event_t *event, void *user_data)
{
    (void)event;
    (void)user_data;
    g_online_event_gen++;
}

static bool Host_OnlineGetSnapshot(rml_bridge_online_snapshot_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->profile_supports = Online_ProfileSupportsServices();
    if (!out->profile_supports) {
        return true;
    }

    out->platform_loaded = Online_PlatformLoaded();
    out->platform_caps = Online_PlatformCapabilities();
    if (out->platform_loaded) {
        fntech2_online_provider_info_t pinfo;
        if (Online_GetPlatformProviderInfo(&pinfo) == FNTECH2_ONLINE_RESULT_OK) {
            Q_strlcpy(out->platform_provider, pinfo.name, sizeof(out->platform_provider));
        }
        fntech2_platform_status_t pst;
        if (Online_GetPlatformStatus(&pst) == FNTECH2_ONLINE_RESULT_OK) {
            out->platform_logged_on = (pst.logged_on != 0u);
            out->overlay_active = (pst.overlay_active != 0u);
            out->platform_caps = pst.capabilities;
            out->account_id = pst.account_id;
            Q_strlcpy(out->persona_name, pst.persona_name, sizeof(out->persona_name));
            Q_strlcpy(out->platform_social_id, pst.social_id, sizeof(out->platform_social_id));
        }
    }

    out->service_loaded = Online_ServiceLoaded();
    out->service_caps = Online_ServiceCapabilities();
    out->voice_transmitting = Online_IsVoiceTransmitting();
    if (out->service_loaded) {
        fntech2_online_provider_info_t sinfo;
        if (Online_GetServiceProviderInfo(&sinfo) == FNTECH2_ONLINE_RESULT_OK) {
            Q_strlcpy(out->service_provider, sinfo.name, sizeof(out->service_provider));
        }
        fntech2_online_status_t ost;
        if (Online_GetServiceStatus(&ost) == FNTECH2_ONLINE_RESULT_OK) {
            out->signed_in = (ost.signed_in != 0u);
            out->crossplay_enabled = (ost.crossplay_enabled != 0u);
            out->in_lobby = (ost.in_lobby != 0u);
            out->is_lobby_host = (ost.is_lobby_host != 0u);
            out->service_caps = ost.capabilities;
            Q_strlcpy(out->display_name, ost.display_name, sizeof(out->display_name));
            Q_strlcpy(out->platform_tag, ost.platform_tag, sizeof(out->platform_tag));
            Q_strlcpy(out->social_id, ost.social_id, sizeof(out->social_id));
            Q_strlcpy(out->active_lobby_id, ost.active_lobby_id, sizeof(out->active_lobby_id));
            Q_strlcpy(out->active_room_code, ost.active_room_code, sizeof(out->active_room_code));
        }
        if (out->in_lobby) {
            fntech2_online_lobby_info_t linfo;
            if (Online_GetActiveLobby(&linfo, NULL, 0u, NULL) == FNTECH2_ONLINE_RESULT_OK) {
                if (linfo.lobby_id[0]) Q_strlcpy(out->active_lobby_id, linfo.lobby_id, sizeof(out->active_lobby_id));
                if (linfo.room_code[0]) Q_strlcpy(out->active_room_code, linfo.room_code, sizeof(out->active_room_code));
                Q_strlcpy(out->active_server_name, linfo.server_name, sizeof(out->active_server_name));
                Q_strlcpy(out->active_map, linfo.map_name, sizeof(out->active_map));
                Q_strlcpy(out->active_gametype, linfo.gametype, sizeof(out->active_gametype));
                out->active_players = (int)linfo.current_players;
                out->active_max_players = (int)linfo.max_players;
                out->active_access = (int)linfo.access;
            }
        }
    }
    return true;
}

static bool Host_OnlineSignIn(void)
{
    fntech2_online_result_t rc = Online_SignIn();
    return rc == FNTECH2_ONLINE_RESULT_OK || rc == FNTECH2_ONLINE_RESULT_PENDING;
}

static void Host_OnlineSignOut(void)
{
    Online_SignOut();
}

static bool Host_OnlineSearchLobbies(bool crossplay_only, bool hide_full, const char *search_text)
{
    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    fntech2_online_lobby_filter_t filt;
    memset(&filt, 0, sizeof(filt));
    filt.size = sizeof(filt);
    filt.max_results = 32u;
    filt.protocol_version = prof ? (uint32_t)prof->preferred_protocol : 0u;
    filt.crossplay_only = crossplay_only ? 1u : 0u;
    filt.hide_full = hide_full ? 1u : 0u;
    if (search_text && search_text[0]) {
        Q_strlcpy(filt.search_text, search_text, sizeof(filt.search_text));
    }
    fntech2_online_result_t rc = Online_SearchLobbies(&filt);
    return rc == FNTECH2_ONLINE_RESULT_OK || rc == FNTECH2_ONLINE_RESULT_PENDING;
}

static void Host_OnlineEnumLobbies(void (*sink)(const rml_bridge_online_lobby_t *item, void *ctx), void *ctx)
{
    if (!sink || !Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_SEARCH)) return;
    fntech2_online_lobby_info_t buf[32];
    uint32_t count = 0u;
    if (Online_GetLobbySearchResults(buf, (uint32_t)q_countof(buf), &count) != FNTECH2_ONLINE_RESULT_OK) {
        return;
    }
    for (uint32_t i = 0; i < count; ++i) {
        rml_bridge_online_lobby_t row;
        memset(&row, 0, sizeof(row));
        Q_strlcpy(row.lobby_id, buf[i].lobby_id, sizeof(row.lobby_id));
        Q_strlcpy(row.room_code, buf[i].room_code, sizeof(row.room_code));
        Q_strlcpy(row.server_name, buf[i].server_name, sizeof(row.server_name));
        Q_strlcpy(row.host_name, buf[i].host_name, sizeof(row.host_name));
        Q_strlcpy(row.map_name, buf[i].map_name, sizeof(row.map_name));
        Q_strlcpy(row.gametype, buf[i].gametype, sizeof(row.gametype));
        Q_strlcpy(row.mod_dir, buf[i].mod_dir, sizeof(row.mod_dir));
        row.current_players = (int)buf[i].current_players;
        row.max_players = (int)buf[i].max_players;
        row.crossplay = (buf[i].crossplay != 0u);
        row.joinable = (buf[i].joinable != 0u);
        row.has_password = (buf[i].has_password != 0u);
        sink(&row, ctx);
    }
}

static bool Host_OnlineCreateLobby(int access, int max_players, bool allow_crossplay,
                                   const char *server_name, const char *map_name, const char *gametype)
{
    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    fntech2_online_lobby_create_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.size = sizeof(cfg);
    cfg.access = (access == 1) ? FNTECH2_ONLINE_LOBBY_FRIENDS_ONLY
               : ((access == 2) ? FNTECH2_ONLINE_LOBBY_PRIVATE : FNTECH2_ONLINE_LOBBY_PUBLIC);
    cfg.max_players = (uint32_t)(max_players >= 2 ? max_players : 8);
    cfg.protocol_version = prof ? (uint32_t)prof->preferred_protocol : 0u;
    cfg.allow_crossplay = allow_crossplay ? 1u : 0u;
    cfg.dedicated = 0u;
    Q_strlcpy(cfg.server_name, (server_name && server_name[0]) ? server_name : "fnTech2 Lobby", sizeof(cfg.server_name));
    Q_strlcpy(cfg.map_name, map_name ? map_name : "", sizeof(cfg.map_name));
    Q_strlcpy(cfg.gametype, gametype ? gametype : "dm", sizeof(cfg.gametype));
    const char *mod = FS_ServerGameDir();
    Q_strlcpy(cfg.mod_dir, (mod && mod[0]) ? mod : FS_BaseGame(), sizeof(cfg.mod_dir));
    fntech2_online_result_t rc = Online_CreateLobby(&cfg);
    return rc == FNTECH2_ONLINE_RESULT_OK || rc == FNTECH2_ONLINE_RESULT_PENDING;
}

static bool Host_OnlineJoinLobbyId(const char *lobby_id)
{
    fntech2_online_result_t rc = Online_JoinLobbyById(lobby_id);
    return rc == FNTECH2_ONLINE_RESULT_OK || rc == FNTECH2_ONLINE_RESULT_PENDING;
}

static bool Host_OnlineJoinLobbyCode(const char *room_code)
{
    fntech2_online_result_t rc = Online_JoinLobbyByCode(room_code);
    return rc == FNTECH2_ONLINE_RESULT_OK || rc == FNTECH2_ONLINE_RESULT_PENDING;
}

static bool Host_OnlineLeaveLobby(void)
{
    return Online_LeaveLobby() == FNTECH2_ONLINE_RESULT_OK;
}

static void Host_OnlineEnumLobbyMembers(void (*sink)(const rml_bridge_online_member_t *item, void *ctx), void *ctx)
{
    if (!sink || !Online_HasServiceCapability(FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN)) return;
    fntech2_online_lobby_member_t members[32];
    uint32_t count = 0u;
    if (Online_GetActiveLobby(NULL, members, (uint32_t)q_countof(members), &count) != FNTECH2_ONLINE_RESULT_OK) {
        return;
    }
    for (uint32_t i = 0; i < count; ++i) {
        rml_bridge_online_member_t row;
        memset(&row, 0, sizeof(row));
        row.peer_id = members[i].peer_id;
        Q_strlcpy(row.display_name, members[i].display_name, sizeof(row.display_name));
        Q_strlcpy(row.platform_tag, members[i].platform_tag, sizeof(row.platform_tag));
        Q_strlcpy(row.social_id, members[i].social_id, sizeof(row.social_id));
        row.is_host = (members[i].is_host != 0u);
        row.is_local = (members[i].is_local != 0u);
        row.is_muted = (members[i].is_muted != 0u);
        row.is_speaking = (members[i].is_speaking != 0u);
        sink(&row, ctx);
    }
}

static bool Host_OnlineKickMember(uint64_t peer_id)
{
    return Online_KickLobbyMember(peer_id) == FNTECH2_ONLINE_RESULT_OK;
}

static bool Host_OnlineSendChat(const char *message, bool is_team)
{
    return Online_SendLobbyChat(message, is_team) == FNTECH2_ONLINE_RESULT_OK;
}

static bool Host_OnlineSetVoiceTx(bool transmitting)
{
    return Online_SetVoiceTransmit(transmitting) == FNTECH2_ONLINE_RESULT_OK;
}

static bool Host_OnlineSetPeerMuted(uint64_t peer_id, bool muted)
{
    return Online_SetPeerMuted(peer_id, muted) == FNTECH2_ONLINE_RESULT_OK;
}

static void Host_OnlineEnumFriends(void (*sink)(const rml_bridge_online_friend_t *item, void *ctx), void *ctx)
{
    if (!sink || !Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_FRIENDS)) return;
    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    uint32_t active_app = (prof && prof->steam_app_id) ? (uint32_t)strtoul(prof->steam_app_id, NULL, 10) : 0u;
    fntech2_platform_friend_t friends[32];
    uint32_t count = 0u;
    if (Online_GetFriends(friends, (uint32_t)q_countof(friends), &count) != FNTECH2_ONLINE_RESULT_OK) {
        return;
    }
    for (uint32_t i = 0; i < count; ++i) {
        rml_bridge_online_friend_t row;
        memset(&row, 0, sizeof(row));
        row.account_id = friends[i].account_id;
        Q_strlcpy(row.persona_name, friends[i].persona_name, sizeof(row.persona_name));
        Q_strlcpy(row.presence, friends[i].presence, sizeof(row.presence));
        Q_strlcpy(row.connect_string, friends[i].connect_string, sizeof(row.connect_string));
        row.persona_state = (int)friends[i].persona_state;
        row.in_same_game = (active_app != 0u && friends[i].app_id == active_app);
        sink(&row, ctx);
    }
}

static bool Host_OnlineInviteFriend(uint64_t account_id)
{
    char conn[FNTECH2_ONLINE_TEXT_CAPACITY];
    conn[0] = '\0';
    fntech2_online_status_t ost;
    if (Online_GetServiceStatus(&ost) == FNTECH2_ONLINE_RESULT_OK &&
        ost.in_lobby && ost.active_lobby_id[0] && !strpbrk(ost.active_lobby_id, ";\n\r\"")) {
        Q_snprintf(conn, sizeof(conn), "+connect_lobby %s", ost.active_lobby_id);
    }
    return Online_InviteFriend(account_id, conn) == FNTECH2_ONLINE_RESULT_OK;
}

static bool Host_OnlineOpenOverlay(const char *dialog, uint64_t subject_id)
{
    return Online_OpenOverlayDialog(dialog, subject_id) == FNTECH2_ONLINE_RESULT_OK;
}

static bool Host_OnlineQueryAddons(void)
{
    fntech2_online_result_t rc = Online_QueryAddons();
    return rc == FNTECH2_ONLINE_RESULT_OK || rc == FNTECH2_ONLINE_RESULT_PENDING;
}

static void Host_OnlineEnumAddons(void (*sink)(const rml_bridge_online_addon_t *item, void *ctx), void *ctx)
{
    if (!sink || !Online_HasServiceCapability(FNTECH2_ONLINE_CAP_ADDONS)) return;
    fntech2_online_addon_t addons[32];
    uint32_t count = 0u;
    if (Online_GetAddonResults(addons, (uint32_t)q_countof(addons), &count) != FNTECH2_ONLINE_RESULT_OK) {
        return;
    }
    for (uint32_t i = 0; i < count; ++i) {
        rml_bridge_online_addon_t row;
        memset(&row, 0, sizeof(row));
        row.addon_id = addons[i].addon_id;
        row.size_bytes = addons[i].size_bytes;
        row.installed = (addons[i].installed != 0u);
        Q_strlcpy(row.slug, addons[i].slug, sizeof(row.slug));
        Q_strlcpy(row.title, addons[i].title, sizeof(row.title));
        Q_strlcpy(row.version, addons[i].version, sizeof(row.version));
        sink(&row, ctx);
    }
}

static bool Host_OnlineDownloadAddon(uint64_t addon_id)
{
    fntech2_online_result_t rc = Online_DownloadAddon(addon_id);
    return rc == FNTECH2_ONLINE_RESULT_OK || rc == FNTECH2_ONLINE_RESULT_PENDING;
}

static bool EnsureRuntime(void)
{
    if (g_rml)
        return true;
    if (!ModernModeWanted())
        return false;
    if (r_config.width < 1 || r_config.height < 1)
        return false;

    rml_bridge_host_t host;
    memset(&host, 0, sizeof(host));
    host.get_time_sec           = Host_GetTimeSec;
    host.log                    = Host_Log;
    host.get_cvar               = Host_GetCvar;
    host.set_cvar               = Host_SetCvar;
    host.exec_cmd               = Host_ExecCmd;
    host.get_profile_key        = Host_GetProfileKey;
    host.get_profile_title      = Host_GetProfileTitle;
    host.get_renderer_name      = Host_GetRendererName;
    host.get_version_string     = Host_GetVersionString;
    host.get_active_game_dir    = Host_GetActiveGameDir;
    host.get_base_game_dir      = Host_GetBaseGameDir;
    host.is_in_game             = Host_IsInGame;
    host.get_current_map_label  = Host_GetCurrentMapLabel;
    host.vulkan_compiled        = Host_VulkanCompiled;
    host.get_clipboard          = Host_GetClipboard;
    host.free_clipboard         = Host_FreeClipboard;
    host.set_clipboard          = Host_SetClipboard;
    host.load_vfs_file          = Host_LoadVfsFile;
    host.free_vfs_file          = Host_FreeVfsFile;
    host.load_vfs_file_async    = Host_LoadVfsFileAsync;
    host.free_vfs_file_async    = Host_FreeVfsFileAsync;
    host.vfs_file_exists        = Host_VfsFileExists;
    host.run_preset_autodetect  = Host_RunPresetAutoDetect;
    host.on_close_menu          = Host_OnCloseMenu;
    host.on_switch_classic      = Host_OnSwitchClassic;
    host.play_sound             = Host_PlaySound;
    host.compile_geometry       = Host_CompileGeometry;
    host.render_geometry        = Host_RenderGeometry;
    host.release_geometry       = Host_ReleaseGeometry;
    host.create_texture         = Host_CreateTexture;
    host.load_texture           = Host_LoadTexture;
    host.release_texture        = Host_ReleaseTexture;
    host.get_game_logo_size     = Host_GetGameLogoSize;
    host.render_sdf_panel       = Host_RenderSdfPanel;
    host.push_layer             = Host_PushLayer;
    host.composite_layer        = Host_CompositeLayer;
    host.pop_layer              = Host_PopLayer;
    host.queue_async_work       = Host_QueueAsyncWork;
    host.enum_maps              = Host_EnumMaps;
    host.enum_episodes          = Host_EnumEpisodes;
    host.get_demo_status        = Host_GetDemoStatus;
    host.get_key_bindings       = Host_GetKeyBindings;
    host.bind_key_num           = Host_BindKeyNum;
    host.unbind_cmd             = Host_UnbindCmd;
    host.keynum_to_name         = Host_KeynumToName;
    host.get_key_binding_cmd    = Host_GetKeyBindingCmd;
    host.reset_default_binds    = Host_ResetDefaultBinds;
    host.enum_saves             = Host_EnumSaves;
    host.enum_demos             = Host_EnumDemos;
    host.enum_mods              = Host_EnumMods;
    host.enum_player_models     = Host_EnumPlayerModels;
    host.enum_player_skins      = Host_EnumPlayerSkins;
    host.enum_audio_devices     = Host_EnumAudioDevices;
    host.enum_hrtf_profiles     = Host_EnumHrtfProfiles;
    host.enum_displays          = Host_EnumDisplays;
    host.get_now_playing        = Host_GetNowPlaying;
    host.enum_gamepads          = Host_EnumGamepads;
    host.get_gamepad_telemetry  = Host_GetGamepadTelemetry;
    host.get_storage_info       = Host_GetStorageInfo;
    host.open_storage_folder    = Host_OpenStorageFolder;
    host.pick_storage_folder    = Host_PickStorageFolder;
    host.clean_storage_caches   = Host_CleanStorageCaches;
    host.request_server_refresh = Host_RequestServerRefresh;
    host.has_screen_keyboard    = Host_HasScreenKeyboard;
    host.get_last_input_device  = Host_GetLastInputDevice;
    host.is_fullscreen_cursor_hidden = Host_IsFullscreenCursorHidden;
    host.con_get_state          = Host_ConGetState;
    host.con_get_raw_line_count = Host_ConGetRawLineCount;
    host.con_get_raw_line       = Host_ConGetRawLine;
    host.con_get_notify_lines   = Host_ConGetNotifyLines;
    host.con_set_edit           = Host_ConSetEdit;
    host.con_set_caret          = Host_ConSetCaret;
    host.con_submit             = Host_ConSubmit;
    host.con_close              = Host_ConClose;
    host.con_history_step       = Host_ConHistoryStep;
    host.con_scroll_by          = Host_ConScrollBy;
    host.con_scroll_to_frac     = Host_ConScrollToFrac;
    host.con_scroll_to_edge     = Host_ConScrollToEdge;
    host.con_clear_log          = Host_ConClearLog;
    host.con_insert_text        = Host_ConInsertText;
    host.con_paste              = Host_ConPaste;
    host.con_enum_commands      = Host_ConEnumCommands;
    host.con_enum_cvars         = Host_ConEnumCvars;
    host.con_find_cvar          = Host_ConFindCvar;
    host.con_enum_aliases       = Host_ConEnumAliases;
    host.con_enum_arg_completions = Host_ConEnumArgCompletions;
    host.online_get_snapshot    = Host_OnlineGetSnapshot;
    host.online_sign_in         = Host_OnlineSignIn;
    host.online_sign_out        = Host_OnlineSignOut;
    host.online_search_lobbies  = Host_OnlineSearchLobbies;
    host.online_enum_lobbies    = Host_OnlineEnumLobbies;
    host.online_create_lobby    = Host_OnlineCreateLobby;
    host.online_join_lobby_id   = Host_OnlineJoinLobbyId;
    host.online_join_lobby_code = Host_OnlineJoinLobbyCode;
    host.online_leave_lobby     = Host_OnlineLeaveLobby;
    host.online_enum_lobby_members = Host_OnlineEnumLobbyMembers;
    host.online_kick_member     = Host_OnlineKickMember;
    host.online_send_chat       = Host_OnlineSendChat;
    host.online_set_voice_tx    = Host_OnlineSetVoiceTx;
    host.online_set_peer_muted  = Host_OnlineSetPeerMuted;
    host.online_enum_friends    = Host_OnlineEnumFriends;
    host.online_invite_friend   = Host_OnlineInviteFriend;
    host.online_open_overlay    = Host_OnlineOpenOverlay;
    host.online_query_addons    = Host_OnlineQueryAddons;
    host.online_enum_addons     = Host_OnlineEnumAddons;
    host.online_download_addon  = Host_OnlineDownloadAddon;

    g_last_audio_dev_gen = S_GetOutputDeviceListGeneration();
    g_last_gamepad_gen = IN_Gamepad_GetTopologyGeneration();
    g_last_online_event_gen = g_online_event_gen;
    if (Online_ProfileSupportsServices() &&
        (Online_PlatformLoaded() || Online_ServiceLoaded()) &&
        !g_online_observer_attached) {
        g_online_observer_attached = Online_AddEventObserver(Host_OnlineEventObserver, NULL);
    }

    g_rml = RmlBridge_Create(&host, r_config.width, r_config.height, Host_DpiScale());
    if (!g_rml) {
        Com_WPrintf("Modern RmlUi initialization failed; falling back to classic UI.\n");
        return false;
    }
    return true;
}

static void DestroyRuntime(void)
{
    if (g_online_observer_attached) {
        Online_RemoveEventObserver(Host_OnlineEventObserver, NULL);
        g_online_observer_attached = false;
    }
    if (g_rml) {
        RmlBridge_Destroy(g_rml);
        g_rml = NULL;
    }
    Z_Freep((void *)&g_owned_textures);
    g_owned_texture_count = 0;
    g_owned_texture_cap = 0;
    g_pending_switch_classic = false;
    memset(&g_preview, 0, sizeof(g_preview));
}

static void RenderPlayerPreview3D(unsigned realtime)
{
    if (!g_rml || Com_GameUsesQ1Runtime())
        return;

    rml_bridge_rect_t rect;
    char model[MAX_QPATH] = { 0 };
    char skin[MAX_QPATH] = { 0 };
    if (!RmlBridge_IsPlayerPreviewActive(g_rml, &rect, model, sizeof(model), skin, sizeof(skin))) {
        g_preview.loaded = false;
        return;
    }

    int rw = rect.right - rect.left;
    int rh = rect.bottom - rect.top;
    if (rw < 32 || rh < 32)
        return;

    if (!g_preview.loaded || Q_stricmp(g_preview.model, model) || Q_stricmp(g_preview.skin, skin)) {
        memset(&g_preview, 0, sizeof(g_preview));
        Q_strlcpy(g_preview.model, model[0] ? model : "male", sizeof(g_preview.model));
        Q_strlcpy(g_preview.skin, skin[0] ? skin : "grunt", sizeof(g_preview.skin));

        static const vec3_t origin = { 46.0f, 0.0f, 0.0f };
        static const vec3_t angles = { 0.0f, 240.0f, 0.0f };

        for (int i = 0; i < 2; ++i) {
            g_preview.entities[i].flags = RF_FULLBRIGHT;
            VectorCopy(origin, g_preview.entities[i].origin);
            VectorCopy(origin, g_preview.entities[i].oldorigin);
            VectorCopy(angles, g_preview.entities[i].angles);
        }

        char scratch[MAX_QPATH];
        Q_concat(scratch, sizeof(scratch), "players/", g_preview.model, "/tris.md2");
        g_preview.entities[0].model = R_RegisterModel(scratch);
        if (g_preview.entities[0].model) {
            g_preview.refdef.num_entities = 1;
            Q_concat(scratch, sizeof(scratch), "players/", g_preview.model, "/", g_preview.skin, ".pcx");
            g_preview.entities[0].skin = R_RegisterSkin(scratch);

            if (uis.weaponModel[0]) {
                Q_concat(scratch, sizeof(scratch), "players/", g_preview.model, "/", uis.weaponModel);
                g_preview.entities[1].model = R_RegisterModel(scratch);
                if (g_preview.entities[1].model) {
                    g_preview.refdef.num_entities = 2;
                }
            }
        }
        g_preview.refdef.entities = g_preview.entities;
        g_preview.refdef.rdflags = RDF_NOWORLDMODEL;
        g_preview.refdef.view_count = 1;
        g_preview.anim_time = realtime;
        g_preview.anim_old_time = realtime;
        g_preview.loaded = true;
    }

    if (g_preview.refdef.num_entities <= 0)
        return;

    if (g_preview.anim_time < realtime) {
        g_preview.anim_old_time = g_preview.anim_time;
        g_preview.anim_time += 120;
        if (g_preview.anim_time < realtime)
            g_preview.anim_time = realtime;
        int frame = (g_preview.anim_time / 120) % 40;
        for (int i = 0; i < g_preview.refdef.num_entities; ++i) {
            g_preview.entities[i].oldframe = g_preview.entities[i].frame;
            g_preview.entities[i].frame = frame;
        }
    }

    float backlerp = 0.0f;
    if (g_preview.anim_time != g_preview.anim_old_time) {
        backlerp = 1.0f - (float)(realtime - g_preview.anim_old_time) /
                          (float)(g_preview.anim_time - g_preview.anim_old_time);
    }
    float yaw = 200.0f + fmodf((float)realtime * 0.03f, 360.0f);
    for (int i = 0; i < g_preview.refdef.num_entities; ++i) {
        g_preview.entities[i].backlerp = backlerp;
        g_preview.entities[i].angles[1] = yaw;
    }

    g_preview.refdef.x = rect.left;
    g_preview.refdef.y = rect.top;
    g_preview.refdef.width = rw;
    g_preview.refdef.height = rh;
    g_preview.refdef.time = realtime * 0.001f;
    Aspect_CalcFovPair(90.0f, 1.0f, 1.0f, (float)rw, (float)rh, FOV_SCALE_AUTO,
                       &g_preview.refdef.fov_x, &g_preview.refdef.fov_y);

    R_RenderFrame(&g_preview.refdef);
    R_SetScale(1.0f);
}

static void ui_backend_changed(cvar_t *self)
{
    if (g_syncing_backend)
        return;
    g_syncing_backend = true;

    bool modern = ModernModeWanted();
    if (ui_rmlui) {
        Cvar_SetByVar(ui_rmlui, modern ? "1" : "0", FROM_CODE);
    }

    if (!modern) {
        bool was_open = g_rml && RmlBridge_IsMenuOpen(g_rml);
        DestroyRuntime();
        if (was_open) {
            Key_SetDest(Key_GetDest() & ~KEY_MENU);
        }
    } else if (Key_GetDest() & KEY_MENU) {
        UI_OpenMenu(cls.state == ca_active ? UIMENU_GAME : UIMENU_MAIN);
    }
    IN_Activate();

    g_syncing_backend = false;
}

static void ui_rmlui_changed(cvar_t *self)
{
    if (g_syncing_backend)
        return;
    g_syncing_backend = true;

    bool modern = (self->integer != 0);
    if (ui_backend) {
        Cvar_SetByVar(ui_backend, modern ? "modern" : "classic", FROM_CODE);
    }
    if (!modern) {
        bool was_open = g_rml && RmlBridge_IsMenuOpen(g_rml);
        DestroyRuntime();
        if (was_open) {
            Key_SetDest(Key_GetDest() & ~KEY_MENU);
        }
    }
    IN_Activate();

    g_syncing_backend = false;
}

static void ui_visual_cvar_changed(cvar_t *self)
{
    (void)self;
    if (g_rml) {
        RmlBridge_SyncFromCvars(g_rml);
    }
}

static void UI_ModernOpen_f(void)
{
    const char *screen = (Cmd_Argc() >= 2) ? Cmd_Argv(1) : "title";
    if (!ModernModeWanted()) {
        Cvar_Set("ui_backend", "modern");
    }
    if (!UI_Modern_OpenScreen(screen)) {
        Com_Printf("Could not open modern UI screen '%s'.\n", screen);
        return;
    }
    if (Cmd_Argc() >= 3 && g_rml) {
        if (!Q_stricmp(screen, "settings")) {
            RmlBridge_SetSettingsTab(g_rml, Q_atoi(Cmd_Argv(2)));
        } else if (!Q_stricmp(screen, "multiplayer")) {
            RmlBridge_SetMultiplayerTab(g_rml, Q_atoi(Cmd_Argv(2)));
        } else if (!Q_stricmp(screen, "mods")) {
            RmlBridge_SetModsTab(g_rml, Q_atoi(Cmd_Argv(2)));
        }
    }
    Key_SetDest((Key_GetDest() & ~KEY_CONSOLE) | KEY_MENU);
    Con_Close(true);
}

static void UI_Profile_f(void)
{
    if (!g_rml) {
        Com_Printf("FNTECH2_UI_PERF_JSON {\"backend\":\"%s\",\"initialized\":false}\n",
                   ModernModeWanted() ? "modern" : "classic");
        return;
    }
    char buf[512];
    if (RmlBridge_FormatPerfJson(g_rml, buf, sizeof(buf)) > 0) {
        Com_Printf("%s\n", buf);
    }
}

static void UI_Osk_f(void)
{
    char verb[64] = "";
    int arg_index = -1;
    if (Cmd_Argc() >= 2) {
        Q_strlcpy(verb, Cmd_Argv(1), sizeof(verb));
    }
    if (Cmd_Argc() >= 3) {
        arg_index = Q_atoi(Cmd_Argv(2));
    }
    if (!g_rml && ModernModeWanted()) {
        EnsureRuntime();
    }
    if (!g_rml) {
        Com_Printf("ON_SCREEN_KEYBOARD shown=0 layer=0 shift=0 edit=0 top=0 console=0 focus=\n");
        return;
    }
    char buf[512];
    buf[0] = '\0';
    if (RmlBridge_OskCommand(g_rml, verb, arg_index, buf, sizeof(buf)) > 0) {
        Com_Printf("%s\n", buf);
    }
}

static const cmdreg_t c_ui_modern[] = {
    { "ui_modern_open", UI_ModernOpen_f },
    { "ui_profile", UI_Profile_f },
    { "ui_osk", UI_Osk_f },
    { "osk", UI_Osk_f },
    { NULL, NULL }
};

void UI_Modern_Init(void)
{
    if (g_initialized)
        return;

    bool backend_preset = (Cvar_FindVar("ui_backend") != NULL);
    bool rmlui_preset   = (Cvar_FindVar("ui_rmlui") != NULL);

    ui_backend          = Cvar_Get("ui_backend", "modern", CVAR_ARCHIVE);
    ui_rmlui            = Cvar_Get("ui_rmlui", "1", CVAR_ARCHIVE);
    ui_theme            = Cvar_Get("ui_theme", "auto", CVAR_ARCHIVE);
    ui_hud_mode         = Cvar_Get("ui_hud_mode", "classic", CVAR_ARCHIVE);
    ui_text_scale       = Cvar_Get("ui_text_scale", "100", CVAR_ARCHIVE);
    ui_reduced_motion   = Cvar_Get("ui_reduced_motion", "0", CVAR_ARCHIVE);
    ui_reduced_flashing = Cvar_Get("ui_reduced_flashing", "0", CVAR_ARCHIVE);
    ui_opaque_backing   = Cvar_Get("ui_opaque_backing", "0", CVAR_ARCHIVE);
    ui_high_contrast    = Cvar_Get("ui_high_contrast", "0", CVAR_ARCHIVE);
    ui_prompt_style     = Cvar_Get("ui_prompt_style", "auto", CVAR_ARCHIVE);
    ui_onScreenKeyboard = Cvar_Get("ui_onScreenKeyboard", "1", CVAR_ARCHIVE);
    ui_perf_log         = Cvar_Get("ui_perf_log", "0", 0);

    /* Reconcile startup command-line alias (+set ui_rmlui 0|1) with ui_backend */
    g_syncing_backend = true;
    if (rmlui_preset && !backend_preset) {
        Cvar_SetByVar(ui_backend, ui_rmlui->integer ? "modern" : "classic", FROM_CODE);
    } else {
        Cvar_SetByVar(ui_rmlui, ModernModeWanted() ? "1" : "0", FROM_CODE);
    }
    g_syncing_backend = false;

    ui_backend->changed          = ui_backend_changed;
    ui_rmlui->changed            = ui_rmlui_changed;
    ui_theme->changed            = ui_visual_cvar_changed;
    ui_text_scale->changed       = ui_visual_cvar_changed;
    ui_reduced_motion->changed   = ui_visual_cvar_changed;
    ui_opaque_backing->changed   = ui_visual_cvar_changed;
    ui_high_contrast->changed    = ui_visual_cvar_changed;
    ui_prompt_style->changed     = ui_visual_cvar_changed;
    ui_onScreenKeyboard->changed = ui_visual_cvar_changed;
    ui_hud_mode->changed         = ui_visual_cvar_changed;

    Cmd_Register(c_ui_modern);
    g_initialized = true;
    /* Note: Zero-cost classic invariant — do NOT initialize RmlUi here!
     * It initializes lazily on first modern menu open or modern HUD draw. */
}

void UI_Modern_Shutdown(void)
{
    if (!g_initialized)
        return;

    DestroyRuntime();

    if (ui_backend)          ui_backend->changed = NULL;
    if (ui_rmlui)            ui_rmlui->changed = NULL;
    if (ui_theme)            ui_theme->changed = NULL;
    if (ui_text_scale)       ui_text_scale->changed = NULL;
    if (ui_reduced_motion)   ui_reduced_motion->changed = NULL;
    if (ui_opaque_backing)   ui_opaque_backing->changed = NULL;
    if (ui_high_contrast)    ui_high_contrast->changed = NULL;
    if (ui_prompt_style)     ui_prompt_style->changed = NULL;
    if (ui_onScreenKeyboard) ui_onScreenKeyboard->changed = NULL;
    if (ui_hud_mode)         ui_hud_mode->changed = NULL;

    Cmd_Deregister(c_ui_modern);
    g_initialized = false;
}

void UI_Modern_ModeChanged(void)
{
    if (g_rml && r_config.width > 0 && r_config.height > 0) {
        RmlBridge_Resize(g_rml, r_config.width, r_config.height, Host_DpiScale());
    }
}

void UI_Modern_OnDisplaysChanged(void)
{
    if (g_rml) {
        RmlBridge_RefreshDisplays(g_rml);
    }
}

bool UI_Modern_Enabled(void)
{
    return g_initialized && ModernModeWanted();
}

bool UI_Modern_IsActive(void)
{
    return g_rml != NULL && RmlBridge_IsMenuOpen(g_rml);
}

bool UI_Modern_IsTransparent(void)
{
    if (!g_rml || !RmlBridge_IsMenuOpen(g_rml))
        return true;
    return !RmlBridge_IsOpaque(g_rml);
}

bool UI_Modern_OpenMenu(uiMenu_t menu)
{
    if (!UI_Modern_Enabled())
        return false;

    if (menu == UIMENU_NONE) {
        UI_Modern_ForceMenuOff();
        return true;
    }

    if (menu == UIMENU_DEFAULT) {
        cvar_t *uo = Cvar_FindVar("ui_open");
        if (!uo || !uo->integer) {
            return true;
        }
    }

    return UI_Modern_OpenScreen("title");
}

bool UI_Modern_OpenScreen(const char *screen_name)
{
    if (!UI_Modern_Enabled())
        return false;
    if (!EnsureRuntime())
        return false;

    static int s_last_w, s_last_h;
    static float s_last_dpi;
    float dpi = Host_DpiScale();
    if (r_config.width != s_last_w || r_config.height != s_last_h || dpi != s_last_dpi) {
        s_last_w = r_config.width;
        s_last_h = r_config.height;
        s_last_dpi = dpi;
        RmlBridge_Resize(g_rml, r_config.width, r_config.height, dpi);
    }
    if (!RmlBridge_OpenScreen(g_rml, screen_name))
        return false;

    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    const fntech2_game_ui_spec_t *spec = Com_GameUI_SpecById(prof ? prof->id : FNTECH2_PROFILE_INVALID);
    if (spec && spec->menu_sound_open && spec->menu_sound_open[0]) {
        Host_PlaySound(spec->menu_sound_open);
    }
    return true;
}

void UI_Modern_ForceMenuOff(void)
{
    if (g_rml) {
        RmlBridge_CloseMenu(g_rml);
    }
    g_preview.loaded = false;
}

void UI_Modern_Frame(int msec)
{
    (void)msec;
    if (g_pending_switch_classic) {
        g_pending_switch_classic = false;
        Cvar_Set("ui_backend", "classic");
        UI_OpenMenu(cls.state == ca_active ? UIMENU_GAME : UIMENU_MAIN);
        return;
    }
    if (!g_rml)
        return;
    if (!RmlBridge_IsMenuOpen(g_rml) && !RmlBridge_IsConsoleActive(g_rml) && !RmlBridge_IsOskActive(g_rml))
        return;
    if (RmlBridge_IsMenuOpen(g_rml)) {
        unsigned dev_gen = S_GetOutputDeviceListGeneration();
        unsigned gp_gen = IN_Gamepad_GetTopologyGeneration();
        uint32_t save_gen = SaveUI_GetGeneration();
        uint32_t onl_gen = g_online_event_gen;
        if (dev_gen != g_last_audio_dev_gen || gp_gen != g_last_gamepad_gen ||
            save_gen != g_last_save_gen || onl_gen != g_last_online_event_gen) {
            g_last_audio_dev_gen = dev_gen;
            g_last_gamepad_gen = gp_gen;
            g_last_save_gen = save_gen;
            g_last_online_event_gen = onl_gen;
            RmlBridge_SyncFromCvars(g_rml);
        }
    }
    RmlBridge_Tick(g_rml, Host_GetTimeSec());
}

void UI_Modern_Draw(unsigned realtime)
{
    if (!g_rml || !RmlBridge_IsMenuOpen(g_rml))
        return;

    R_SetScale(1.0f);
    R_SetClipRect(NULL);
    RmlBridge_RenderMenu(g_rml);
    R_SetClipRect(NULL);

    /* Render live 3D player character preview when Player Setup is active */
    RenderPlayerPreview3D(realtime);

    R_SetScale(1.0f);

    if (ui_perf_log && ui_perf_log->integer) {
        g_perf_frame_counter++;
        if (g_perf_frame_counter >= 60) {
            g_perf_frame_counter = 0;
            UI_Profile_f();
        }
    }
}

bool UI_Modern_DrawHud(unsigned realtime)
{
    if (!UI_Modern_Enabled() || !ui_hud_mode)
        return false;
    if (!Q_stricmp(ui_hud_mode->string, "classic"))
        return false;
    if (UI_Modern_IsActive())
        return false;
    if (!Host_IsInGame())
        return false;

    /* Respect game-DLL layout/scoreboard/inventory screens */
    if (!Com_GameUsesQ1Runtime()) {
        if (CL_GetLayoutFlags(&cl.frame.ps) & (LAYOUTS_LAYOUT | LAYOUTS_INVENTORY | LAYOUTS_HELP | LAYOUTS_HIDE_HUD))
            return false;
    } else if (q1_cl.intermission || q1_cl.showscores || Q1_CSQC_IsActive()) {
        return false;
    }

    if (!EnsureRuntime())
        return false;

    g_hud_frames++;
    if (g_hud_last_ms == 0 || realtime < g_hud_last_ms) {
        g_hud_last_ms = realtime;
        g_hud_frames = 0;
        if (cls.frametime > 0.0001f) {
            g_hud_fps = (int)(1.0f / cls.frametime + 0.5f);
        }
    } else if (realtime >= g_hud_last_ms + 250) {
        unsigned dt = realtime - g_hud_last_ms;
        if (dt > 0 && dt < 5000 && g_hud_frames > 0) {
            g_hud_fps = (int)((g_hud_frames * 1000u) / dt);
        }
        g_hud_frames = 0;
        g_hud_last_ms = realtime;
    }

    rml_bridge_hud_t hud;
    memset(&hud, 0, sizeof(hud));
    hud.fps = g_hud_fps;
    hud.ping_ms = -1;
    hud.speed_ups = -1;
    char comp_clock_buf[24] = "";
    if (!Com_GameUsesQ1Runtime()) {
        int ping = -1;
        if (!cls.demo.playback && cl.maxclients > 1 && cls.netchan.outgoing_sequence > 0) {
            int seq = cls.netchan.incoming_acknowledged & CMD_MASK;
            if (cl.history[seq].sent && cl.history[seq].rcvd >= cl.history[seq].sent)
                ping = (int)(cl.history[seq].rcvd - cl.history[seq].sent);
        }
        hud.ping_ms = ping;
        const float vx = cl.predicted_velocity[0];
        const float vy = cl.predicted_velocity[1];
        hud.speed_ups = (int)(sqrtf(vx * vx + vy * vy) + 0.5f);
        unsigned sec = (cl.time > 0) ? ((unsigned)cl.time / 1000u) : 0u;
        Q_snprintf(comp_clock_buf, sizeof(comp_clock_buf), "%u:%02u", sec / 60u, sec % 60u);
        hud.clock_label = comp_clock_buf;
    }
    hud.show_hud = true;

    char np_title[128];
    char np_fmt[16];
    char np_line[192];
    bool np_paused = false;
    float np_alpha = 0.0f;
    np_line[0] = '\0';
    if (OGG_GetNowPlaying(np_title, sizeof(np_title), np_fmt, sizeof(np_fmt), &np_paused, &np_alpha) &&
        np_alpha > 0.01f) {
        if (np_fmt[0]) {
            Q_snprintf(np_line, sizeof(np_line), "%s %s [%s]",
                       np_paused ? "PAUSED:" : "NOW PLAYING:", np_title, np_fmt);
        } else {
            Q_snprintf(np_line, sizeof(np_line), "%s %s",
                       np_paused ? "PAUSED:" : "NOW PLAYING:", np_title);
        }
        hud.now_playing = np_line;
    }

    char sub_bufs[4][360];
    s_subtitle_line_t sub_lines[4];
    size_t sub_count = S_Subtitles_GetVisible(sub_lines, q_countof(sub_lines));
    if (sub_count > 0) {
        for (size_t i = 0; i < sub_count && i < 4; i++) {
            S_Subtitles_FormatLine(&sub_lines[i], sub_bufs[i], sizeof(sub_bufs[i]));
            hud.subtitle_lines[i] = sub_bufs[i];
        }
        hud.subtitle_count = (int)sub_count;
        hud.subtitle_line = sub_bufs[sub_count - 1];
    }

    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    const fntech2_game_ui_spec_t *spec = Com_GameUI_SpecById(prof ? prof->id : FNTECH2_PROFILE_INVALID);

    if (Com_GameUsesQ1Runtime()) {
        hud.health = q1_cl.stats[Q1_STAT_HEALTH];
        hud.armor = q1_cl.stats[Q1_STAT_ARMOR];
        hud.ammo = q1_cl.stats[Q1_STAT_AMMO];
        hud.map_label = q1_cl.levelname[0] ? q1_cl.levelname : (prof && prof->title ? prof->title : "Quake");
    } else if (Com_GameIsHeretic2()) {
        hud.health = cl.frame.ps.stats[1];
        hud.armor = cl.frame.ps.stats[35];
        hud.ammo = cl.frame.ps.stats[3];
        hud.map_label = cl.configstrings[CS_NAME][0] ? cl.configstrings[CS_NAME] : cl.mapname;
    } else if (Com_GameIsKingpin()) {
        hud.health = cl.frame.ps.stats[KP_STAT_HEALTH];
        hud.armor = cl.frame.ps.stats[KP_STAT_ARMOR1] + cl.frame.ps.stats[KP_STAT_ARMOR2] + cl.frame.ps.stats[KP_STAT_ARMOR3];
        hud.ammo = cl.frame.ps.stats[KP_STAT_AMMO];
        hud.map_label = cl.configstrings[CS_NAME][0] ? cl.configstrings[CS_NAME] : cl.mapname;
    } else if (Com_GameIsSiN()) {
        hud.health = cl.frame.ps.stats[SIN_STAT_HEALTH];
        hud.armor = cl.frame.ps.stats[SIN_STAT_ARMOR];
        hud.ammo = cl.frame.ps.stats[SIN_STAT_AMMO];
        hud.map_label = cl.configstrings[CS_NAME][0] ? cl.configstrings[CS_NAME] : cl.mapname;
    } else if (Com_GameIsAnachronox()) {
        hud.health = cl.frame.ps.stats[ANOX_STAT_P0_HP];
        hud.armor = cl.frame.ps.stats[ANOX_STAT_P0_NRG];
        hud.ammo = cl.frame.ps.stats[ANOX_STAT_PARTY_COUNT];
        hud.map_label = cl.configstrings[CS_NAME][0] ? cl.configstrings[CS_NAME] : cl.mapname;
    } else {
        hud.health = cl.frame.ps.stats[STAT_HEALTH];
        hud.armor = cl.frame.ps.stats[STAT_ARMOR];
        hud.ammo = cl.frame.ps.stats[STAT_AMMO];
        hud.map_label = cl.configstrings[CS_NAME][0] ? cl.configstrings[CS_NAME] : cl.mapname;
    }

    if (spec) {
        hud.slot_count = spec->hud_slot_count;
        if (hud.slot_count > FNTECH2_UI_MAX_HUD_SLOTS)
            hud.slot_count = FNTECH2_UI_MAX_HUD_SLOTS;
        for (int i = 0; i < hud.slot_count; ++i)
            hud.slot_labels[i] = spec->hud_slot_labels[i];

        switch (spec->hud_schema) {
        case FNTECH2_HUD_SCHEMA_HEXEN2: {
            int total_art = 0;
            for (int a = H2_STAT_CNT_FIRST; a <= H2_STAT_CNT_INVINCIBILITY; ++a)
                total_art += q1_cl.stats[a];
            hud.slot_values[0] = q1_cl.stats[Q1_STAT_HEALTH];
            hud.slot_values[1] = q1_cl.stats[Q1_STAT_ARMOR];
            hud.slot_values[2] = q1_cl.stats[H2_STAT_BLUEMANA];
            hud.slot_values[3] = q1_cl.stats[H2_STAT_GREENMANA];
            hud.slot_values[4] = total_art;
            break;
        }
        case FNTECH2_HUD_SCHEMA_HERETIC2:
            hud.slot_values[0] = cl.frame.ps.stats[1];
            hud.slot_values[1] = (cl.frame.ps.stats[2] > 0) ? cl.frame.ps.stats[3] : 0;
            hud.slot_values[2] = (cl.frame.ps.stats[34] > 0) ? cl.frame.ps.stats[35] : 0;
            break;
        case FNTECH2_HUD_SCHEMA_KINGPIN:
            hud.slot_values[0] = hud.health;
            hud.slot_values[1] = hud.armor;
            hud.slot_values[2] = hud.ammo;
            hud.slot_values[3] = cl.frame.ps.stats[KP_STAT_CASH];
            break;
        case FNTECH2_HUD_SCHEMA_ANACHRONOX:
            hud.slot_values[0] = cl.frame.ps.stats[ANOX_STAT_P0_HP];
            hud.slot_values[1] = cl.frame.ps.stats[ANOX_STAT_P0_NRG];
            hud.slot_values[2] = cl.frame.ps.stats[ANOX_STAT_PARTY_COUNT];
            break;
        case FNTECH2_HUD_SCHEMA_MINIMAL_SP:
            hud.slot_values[0] = hud.health;
            break;
        case FNTECH2_HUD_SCHEMA_FPS_STANDARD:
        default:
            hud.slot_values[0] = hud.health;
            hud.slot_values[1] = hud.armor;
            hud.slot_values[2] = hud.ammo;
            break;
        }
    }

    RmlBridge_Resize(g_rml, r_config.width, r_config.height, Host_DpiScale());
    R_SetScale(1.0f);
    R_SetClipRect(NULL);
    RmlBridge_RenderHud(g_rml, &hud);
    R_SetClipRect(NULL);
    return true;
}

bool UI_Modern_KeyEvent(int key, bool down)
{
    if (!g_rml || !RmlBridge_IsMenuOpen(g_rml))
        return false;

    bool shift = Key_IsDown(K_SHIFT) != 0;
    bool ctrl  = Key_IsDown(K_CTRL) != 0;
    bool alt   = Key_IsDown(K_ALT) != 0;

    if (RmlBridge_IsOskActive(g_rml) && !RmlBridge_IsOskServingConsole(g_rml)) {
        if (RmlBridge_OskKeyEvent(g_rml, key, shift, ctrl, alt, down))
            return true;
    }

    return RmlBridge_OnEngineKey(g_rml, key, shift, ctrl, alt, down);
}

bool UI_Modern_CharEvent(int ch)
{
    if (!g_rml || !RmlBridge_IsMenuOpen(g_rml))
        return false;
    if (ch >= 32) {
        RmlBridge_OnChar(g_rml, (uint32_t)ch);
        return true;
    }
    return false;
}

bool UI_Modern_MouseEvent(int x, int y)
{
    if (!g_rml || !RmlBridge_IsMenuOpen(g_rml))
        return false;
    RmlBridge_OnMouseMove(g_rml, x, y);
    return true;
}

void UI_Modern_MouseEnter(void)
{
    /* No-op: cursor enters via next MouseEvent */
}

void UI_Modern_MouseLeave(void)
{
    if (g_rml && RmlBridge_IsMenuOpen(g_rml)) {
        RmlBridge_OnMouseMove(g_rml, -1, -1);
    }
}

void UI_Modern_StatusEvent(const serverStatus_t *status)
{
    if (!g_rml || !status)
        return;

    const char *info = status->infostring;
    char host[128], mod[64], map[64], maxc[32], crule[64];
    char fl[32], tl[32], dmf[32], ver[64];
    char addr[64];

    /* Info_ValueForKey uses a small rotating static buffer, so copy each value
     * out immediately before querying subsequent keys. */
    Q_strlcpy(host, Info_ValueForKey(info, "hostname"), sizeof(host));
    Q_strlcpy(mod, Info_ValueForKey(info, "game"), sizeof(mod));
    Q_strlcpy(map, Info_ValueForKey(info, "mapname"), sizeof(map));
    Q_strlcpy(maxc, Info_ValueForKey(info, "maxclients"), sizeof(maxc));
    Q_strlcpy(crule, Info_ValueForKey(info, "crule"), sizeof(crule));
    int needpass = Q_atoi(Info_ValueForKey(info, "needpass"));
    int anticheat = Q_atoi(Info_ValueForKey(info, "anticheat"));
    int antilag = Q_atoi(Info_ValueForKey(info, "antilag"));
    int proto = Q_atoi(Info_ValueForKey(info, "protocol"));
    Q_strlcpy(fl, Info_ValueForKey(info, "fraglimit"), sizeof(fl));
    Q_strlcpy(tl, Info_ValueForKey(info, "timelimit"), sizeof(tl));
    Q_strlcpy(dmf, Info_ValueForKey(info, "dmflags"), sizeof(dmf));
    Q_strlcpy(ver, Info_ValueForKey(info, "version"), sizeof(ver));
    Q_strlcpy(addr, NET_AdrToString(&net_from), sizeof(addr));

    if (antilag > 0) {
        if (crule[0])
            Q_strlcat(crule, " [AL]", sizeof(crule));
        else
            Q_strlcpy(crule, "[AL]", sizeof(crule));
    }

    if (!host[0]) Q_strlcpy(host, addr, sizeof(host));
    if (!mod[0]) Q_strlcpy(mod, FS_BaseGame(), sizeof(mod));
    if (!map[0]) Q_strlcpy(map, "unknown", sizeof(map));
    int max_players = maxc[0] ? Q_atoi(maxc) : 0;
    bool prof_compat = true;
    if (proto > 0 && Com_ActiveGameProfile()) {
        prof_compat = Com_GameProfileAllowsProtocol(Com_ActiveGameProfile(), proto);
    }

    int ping = 1;
    if (g_rml_srv_ping_sent_ms > 0 && com_eventTime >= g_rml_srv_ping_sent_ms) {
        unsigned delta = com_eventTime - g_rml_srv_ping_sent_ms;
        ping = (delta > 999u) ? 999 : (delta == 0u ? 1 : (int)delta);
    }

    char players_buf[32];
    Q_snprintf(players_buf, sizeof(players_buf), "%d/%d", status->numPlayers, max_players);

    char roster_buf[512];
    roster_buf[0] = '\0';
    for (int i = 0; i < status->numPlayers && i < MAX_STATUS_PLAYERS; i++) {
        if (i > 0)
            Q_strlcat(roster_buf, ", ", sizeof(roster_buf));
        Q_strlcat(roster_buf,
                  va("%s (%d, %dms)", status->players[i].name,
                     status->players[i].score, status->players[i].ping),
                  sizeof(roster_buf));
    }

    char rules_buf[256];
    Q_snprintf(rules_buf, sizeof(rules_buf), "proto=%d  fraglimit=%s  timelimit=%s  dmflags=%s  %s",
               proto, fl[0] ? fl : "0", tl[0] ? tl : "0",
               dmf[0] ? dmf : "0", ver);

    RmlBridge_AddOrUpdateServerEx(g_rml, host, mod, map, players_buf, addr,
                                  status->numPlayers, max_players, ping,
                                  needpass, anticheat, prof_compat,
                                  crule, roster_buf, rules_buf);
}

void UI_Modern_ErrorEvent(const netadr_t *from)
{
    (void)from;
}

bool UI_Modern_ConsoleDraw(unsigned realtime)
{
    (void)realtime;
    if (!UI_Modern_Enabled() || !Con_IsRetainedWanted())
        return false;
    if (!g_rml && !(cls.key_dest & KEY_CONSOLE)) {
        con_retained_state_t st;
        Con_GetRetainedState(&st);
        con_raw_line_view_t nline;
        if (!st.open && st.current_height <= 0.001f && st.dest_height <= 0.001f &&
            Con_GetNotifyLines(&nline, 1) == 0) {
            return true;
        }
    }
    bool was_uninit = (g_rml == NULL);
    if (!EnsureRuntime())
        return false;
    if (was_uninit && (cls.key_dest & KEY_CONSOLE)) {
        RmlBridge_ConsoleOnOpenStateChanged(g_rml, true);
        IN_Activate();
    }

    RmlBridge_Resize(g_rml, r_config.width, r_config.height, Host_DpiScale());
    R_SetScale(1.0f);
    R_SetClipRect(NULL);
    bool ok = RmlBridge_RenderConsole(g_rml);
    R_SetClipRect(NULL);
    return ok;
}

bool UI_Modern_ConsoleKeyEvent(int key, bool down)
{
    if (!g_rml)
        return false;
    bool shift = Key_IsDown(K_SHIFT) != 0;
    bool ctrl  = Key_IsDown(K_CTRL) != 0;
    bool alt   = Key_IsDown(K_ALT) != 0;
    return RmlBridge_ConsoleKeyEvent(g_rml, key, shift, ctrl, alt, down);
}

bool UI_Modern_ConsoleCharEvent(int ch)
{
    if (!g_rml || ch < 32)
        return false;
    RmlBridge_ConsoleCharEvent(g_rml, (uint32_t)ch);
    return true;
}

bool UI_Modern_ConsoleMouseMove(int x, int y)
{
    if (!g_rml)
        return false;
    RmlBridge_ConsoleMouseMove(g_rml, x, y);
    return true;
}

void UI_Modern_ConsoleMouseLeave(void)
{
    if (g_rml)
        RmlBridge_ConsoleMouseLeave(g_rml);
}

bool UI_Modern_ConsoleHandleEscape(void)
{
    return g_rml ? RmlBridge_ConsoleHandleEscape(g_rml) : false;
}

bool UI_Modern_ConsoleIsActive(void)
{
    return g_rml ? RmlBridge_IsConsoleActive(g_rml) : false;
}

void UI_Modern_ConsoleOnOpenStateChanged(bool open)
{
    if (g_rml) {
        RmlBridge_ConsoleOnOpenStateChanged(g_rml, open);
    }
    IN_Activate();
}

void UI_Modern_ConsolePointerTest(int x, int y, bool has_drag, int end_x, int end_y)
{
    if (!g_rml && ModernModeWanted()) {
        EnsureRuntime();
    }
    if (g_rml) {
        RmlBridge_ConsolePointerTest(g_rml, x, y, has_drag, end_x, end_y);
    }
}

void UI_Modern_ConsoleReport(void)
{
    if (!g_rml) {
        Com_Printf("CONSOLE retained=0 initialized=0\n");
        return;
    }
    char buf[512];
    buf[0] = '\0';
    if (RmlBridge_FormatConsoleReport(g_rml, buf, sizeof(buf)) > 0) {
        Com_Printf("%s\n", buf);
    }
}

void UI_Modern_DrawOsk(unsigned realtime)
{
    (void)realtime;
    if (!g_rml)
        return;
    if (!RmlBridge_IsOskActive(g_rml) && !RmlBridge_IsMenuOpen(g_rml) && !RmlBridge_IsConsoleActive(g_rml))
        return;
    RmlBridge_Resize(g_rml, r_config.width, r_config.height, Host_DpiScale());
    R_SetScale(1.0f);
    R_SetClipRect(NULL);
    RmlBridge_RenderOsk(g_rml);
    R_SetClipRect(NULL);
}

bool UI_Modern_OskIsActive(void)
{
    return g_rml ? RmlBridge_IsOskActive(g_rml) : false;
}

bool UI_Modern_OskServingConsole(void)
{
    return g_rml ? RmlBridge_IsOskServingConsole(g_rml) : false;
}

bool UI_Modern_OskKeyEvent(int key, bool down)
{
    if (!g_rml || !RmlBridge_IsOskActive(g_rml))
        return false;
    bool shift = Key_IsDown(K_SHIFT) != 0;
    bool ctrl  = Key_IsDown(K_CTRL) != 0;
    bool alt   = Key_IsDown(K_ALT) != 0;
    return RmlBridge_OskKeyEvent(g_rml, key, shift, ctrl, alt, down);
}

#endif /* USE_RMLUI */
