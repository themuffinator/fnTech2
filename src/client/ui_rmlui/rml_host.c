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
#include "client/comp_mp.h"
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
#include "common/loc.h"
#include "common/mapdb.h"
#include "common/net/net.h"
#include "common/online.h"
#include "anachronox/anox_game.h"
#include "daikatana/dk_game.h"
#include "format/heretic2.h"
#include "format/pcx.h"
#include "format/sof.h"
#include "q1/h2_defs.h"
#include "q1/hw_defs.h"
#include "q1/q1_client.h"
#include "q1/q1_csqc.h"
#include "q1/q1_wad.h"
#include "shared/kmq2_game.h"
#include "shared/kingpin_game.h"
#include "shared/sin_game.h"
#include "sof/sof_game.h"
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
static float    g_hud_smooth_ft = 1.0f / 60.0f;
static unsigned g_hud_last_ms;
static int      g_hud_frames;
static char     g_hud_last_map[128];
static unsigned g_hud_map_enter_ms;
static fntech2_hud_clearance_t g_hud_clearance;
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
static cvar_t   *ui_hud_layout;
static cvar_t   *ui_hud_font;
static cvar_t   *ui_hud_bg;
static cvar_t   *ui_hud_accent;
static cvar_t   *ui_hud_bar_style;
static cvar_t   *ui_hud_scale;
static cvar_t   *ui_hud_bars;
static cvar_t   *ui_hud_show_map;
static cvar_t   *ui_hud_show_extras;
static cvar_t   *ui_hud_custom;
static cvar_t   *ui_chat_mode;
static cvar_t   *ui_chat_pos;
static cvar_t   *ui_chat_lines;
static cvar_t   *ui_chat_time;
static cvar_t   *ui_chat_width;
static cvar_t   *ui_chat_timestamps;
static cvar_t   *ui_chat_notify;
static cvar_t   *ui_chat_bg;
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

static bool Host_DecodePcxRgba(const byte *raw, size_t len, int *out_w, int *out_h, byte **out_rgba)
{
    if (!raw || len < sizeof(dpcx_t) + 769u) return false;
    const dpcx_t *pcx = (const dpcx_t *)raw;
    if (pcx->manufacturer != 10 || pcx->version != 5 || pcx->encoding != 1 ||
        pcx->bits_per_pixel != 8 || pcx->color_planes != 1)
        return false;

    int w = (LittleShort(pcx->xmax) - LittleShort(pcx->xmin)) + 1;
    int h = (LittleShort(pcx->ymax) - LittleShort(pcx->ymin)) + 1;
    int bpl = LittleShort(pcx->bytes_per_line);
    if (w < 64 || h < 64 || w > 2048 || h > 2048 || bpl < w || bpl > 4096)
        return false;

    const byte *pal = raw + len - 768u;
    const byte *src = raw + sizeof(dpcx_t);
    const byte *end = raw + len - 768u;

    byte *rgba = Z_TagMalloc((size_t)w * (size_t)h * 4u, TAG_UI);
    byte *line = Z_TagMalloc((size_t)bpl, TAG_UI);
    if (!rgba || !line) {
        if (rgba) Z_Free(rgba);
        if (line) Z_Free(line);
        return false;
    }

    bool ok = true;
    for (int y = 0; y < h && ok; ++y) {
        int x = 0;
        while (x < bpl) {
            if (src >= end) { ok = false; break; }
            byte b = *src++;
            int run = 1;
            if ((b & 0xC0u) == 0xC0u) {
                run = b & 0x3Fu;
                if (src >= end) { ok = false; break; }
                b = *src++;
            }
            if (x + run > bpl) run = bpl - x;
            while (run-- > 0) line[x++] = b;
        }
        byte *dst = rgba + (size_t)y * (size_t)w * 4u;
        for (int c = 0; c < w; ++c) {
            byte idx = line[c];
            dst[c * 4 + 0] = pal[idx * 3 + 0];
            dst[c * 4 + 1] = pal[idx * 3 + 1];
            dst[c * 4 + 2] = pal[idx * 3 + 2];
            dst[c * 4 + 3] = (idx == 0u || idx == 255u) ? 0u : 255u;
        }
    }
    Z_Free(line);
    if (!ok) {
        Z_Free(rgba);
        return false;
    }
    *out_w = w;
    *out_h = h;
    *out_rgba = rgba;
    return true;
}

static bool Host_TryDecodeConcharsPath(const char *path, byte **out_rgba, int *out_w, int *out_h)
{
    if (!path || !*path) return false;
    void *raw = NULL;
    int len = FS_LoadFile(path, &raw);
    if (!raw || len <= 16) {
        if (raw) FS_FreeFile(raw);
        return false;
    }

    const char *ext = COM_FileExtension(path);
    byte *rgba = NULL;
    int w = 0, h = 0;
    bool ok = false;

    if (ext && !Q_stricmp(ext, ".pcx")) {
        ok = Host_DecodePcxRgba((const byte *)raw, (size_t)len, &w, &h, &rgba);
    } else if (ext && !Q_stricmp(ext, ".m8")) {
        h2_tex_info_t info;
        if (H2_DecodeM8(raw, (size_t)len, true, &rgba, &info) >= 0 && rgba) {
            w = info.width; h = info.height; ok = true;
        }
    } else if (ext && !Q_stricmp(ext, ".m32")) {
        sof_m32_info_t sinfo;
        if (SoF_DecodeM32(raw, (size_t)len, &rgba, &sinfo) >= 0 && rgba) {
            w = sinfo.width; h = sinfo.height; ok = true;
        }
    } else if (ext && !Q_stricmp(ext, ".lmp")) {
        bool has_alpha = false;
        if (len == 128 * 128) {
            if (Q1_DecodeConchars((const byte *)raw, (size_t)len, &rgba) >= 0 && rgba) {
                w = 128; h = 128; ok = true;
            }
        } else if (Q1_DecodeQPic((const byte *)raw, (size_t)len, &w, &h, &rgba, &has_alpha) >= 0 && rgba) {
            ok = true;
        }
    } else if (ext && (!Q_stricmp(ext, ".png") || !Q_stricmp(ext, ".tga") || !Q_stricmp(ext, ".jpg"))) {
        bool has_alpha = false;
        ok = R_ImageCodec_DecodeMemory((const byte *)raw, (size_t)len, ext, &w, &h, &rgba, &has_alpha);
    }

    FS_FreeFile(raw);
    if (!ok || !rgba || w < 64 || h < 64) {
        if (rgba) Z_Free(rgba);
        return false;
    }
    *out_rgba = rgba;
    *out_w = w;
    *out_h = h;
    return true;
}

static bool Host_ExtractClassicConchars(uint8_t **out_rgba, int *out_w, int *out_h)
{
    if (!out_rgba || !out_w || !out_h) return false;
    *out_rgba = NULL;
    *out_w = 0;
    *out_h = 0;

    if (Com_GameIsHexen2Family()) {
        if (Host_TryDecodeConcharsPath("gfx/menu/conchars.lmp", out_rgba, out_w, out_h)) return true;
        if (Host_TryDecodeConcharsPath("gfx/conchars.lmp", out_rgba, out_w, out_h)) return true;
    }
    if (Com_GameUsesQ1Runtime()) {
        if (Host_TryDecodeConcharsPath("gfx/conchars.png", out_rgba, out_w, out_h)) return true;
        if (Host_TryDecodeConcharsPath("gfx/conchars.tga", out_rgba, out_w, out_h)) return true;
        const q1_wad_t *wad = Q1_Wad_Default();
        if (wad) {
            const q1_wad_lump_t *lump = Q1_Wad_FindLump(wad, "conchars");
            size_t lsz = 0;
            const byte *ldata = lump ? Q1_Wad_LumpData(wad, lump, &lsz) : NULL;
            byte *rgba = NULL;
            if (ldata && lsz >= 128u * 128u && Q1_DecodeConchars(ldata, lsz, &rgba) >= 0 && rgba) {
                *out_rgba = rgba;
                *out_w = 128;
                *out_h = 128;
                return true;
            }
        }
    }
    if (Com_GameIsHeretic2()) {
        if (Host_TryDecodeConcharsPath("pics/misc/conchars.m8", out_rgba, out_w, out_h)) return true;
        if (Host_TryDecodeConcharsPath("pics/misc/conchars.m32", out_rgba, out_w, out_h)) return true;
    }
    if (Com_GameIsSoF()) {
        if (Host_TryDecodeConcharsPath("pics/console/conchars.m32", out_rgba, out_w, out_h)) return true;
        if (Host_TryDecodeConcharsPath("pics/conchars.m32", out_rgba, out_w, out_h)) return true;
    }
    if (Com_GameIsDaikatana()) {
        if (Host_TryDecodeConcharsPath("pics/dkchars.pcx", out_rgba, out_w, out_h)) return true;
        if (Host_TryDecodeConcharsPath("pics/dkchars.tga", out_rgba, out_w, out_h)) return true;
    }
    if (Com_GameIsAnachronox()) {
        if (Host_TryDecodeConcharsPath("graphics/fonts/conchars.pcx", out_rgba, out_w, out_h)) return true;
        if (Host_TryDecodeConcharsPath("graphics/fonts/conchars.tga", out_rgba, out_w, out_h)) return true;
    }

    static const char *const kCommonPaths[] = {
        "pics/conchars.png",
        "pics/conchars.tga",
        "pics/conchars.pcx",
        "fonts/default.tga",
    };
    for (size_t i = 0; i < q_countof(kCommonPaths); ++i) {
        if (Host_TryDecodeConcharsPath(kCommonPaths[i], out_rgba, out_w, out_h))
            return true;
    }
    return false;
}

static void Host_FreeClassicConchars(uint8_t *rgba)
{
    if (rgba)
        Z_Free(rgba);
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

static bool Host_ProbeGameLogoSize(int *out_w, int *out_h)
{
#if USE_PNG
    qhandle_t f;
    byte header[24];
    if (FS_OpenFile("ui/logo.png", &f, FS_MODE_READ) >= 0) {
        int n = FS_Read(header, sizeof(header), f);
        FS_CloseFile(f);
        if (n == sizeof(header) && Host_ReadPngHeaderSize(header, sizeof(header), out_w, out_h))
            return true;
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

// The logo texture lives for the UI session. Cache its dimensions, including
// an absent logo, until a filesystem restart or a new UI session.
static uint64_t g_logo_generation;
static int g_logo_width, g_logo_height;
static bool g_logo_probed;

static bool Host_GetGameLogoSize(int *out_w, int *out_h)
{
    uint64_t generation = FS_GetGeneration();
    if (!g_logo_probed || generation != g_logo_generation) {
        g_logo_generation = generation;
        g_logo_probed = true;
        if (!Host_ProbeGameLogoSize(&g_logo_width, &g_logo_height))
            g_logo_width = g_logo_height = 0;
    }
    if (out_w) *out_w = g_logo_width;
    if (out_h) *out_h = g_logo_height;
    return g_logo_width > 0 && g_logo_height > 0;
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
    host.extract_classic_conchars = Host_ExtractClassicConchars;
    host.free_classic_conchars    = Host_FreeClassicConchars;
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
    g_logo_probed = false;
    g_pending_switch_classic = false;
    memset(&g_preview, 0, sizeof(g_preview));
    memset(&g_hud_clearance, 0, sizeof(g_hud_clearance));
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
    Key_SetDest((Key_GetDest() & ~(KEY_CONSOLE | KEY_MESSAGE)) | KEY_MENU);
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

static void UI_PointerTest_f(void)
{
    if (Cmd_Argc() == 2 && !Q_stricmp(Cmd_Argv(1), "off")) {
        UI_Modern_ConsolePointerTest(-1, -1, false, -1, -1);
    } else if (Cmd_Argc() == 3) {
        UI_Modern_ConsolePointerTest(Q_atoi(Cmd_Argv(1)), Q_atoi(Cmd_Argv(2)), false, -1, -1);
    } else {
        Com_Printf("Usage: ui_pointerTest <x> <y> | off\n");
    }
}

static void UI_HudEditor_f(void)
{
    if (!ModernModeWanted()) {
        Cvar_Set("ui_backend", "modern");
    }
    if (!UI_Modern_OpenScreen("hud_editor")) {
        Com_Printf("Could not open visual HUD designer.\n");
        return;
    }
    Key_SetDest((Key_GetDest() & ~(KEY_CONSOLE | KEY_MESSAGE)) | KEY_MENU);
    Con_Close(true);
}

static const cmdreg_t c_ui_modern[] = {
    { "ui_modern_open", UI_ModernOpen_f },
    { "ui_hud_editor", UI_HudEditor_f },
    { "menu_hud_editor", UI_HudEditor_f },
    { "ui_profile", UI_Profile_f },
    { "ui_pointerTest", UI_PointerTest_f },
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
    ui_hud_layout       = Cvar_Get("ui_hud_layout", "auto", CVAR_ARCHIVE);
    ui_hud_font         = Cvar_Get("ui_hud_font", "modern", CVAR_ARCHIVE);
    ui_hud_bg           = Cvar_Get("ui_hud_bg", "themed", CVAR_ARCHIVE);
    ui_hud_accent       = Cvar_Get("ui_hud_accent", "auto", CVAR_ARCHIVE);
    ui_hud_bar_style    = Cvar_Get("ui_hud_bar_style", "auto", CVAR_ARCHIVE);
    ui_hud_scale        = Cvar_Get("ui_hud_scale", "1.0", CVAR_ARCHIVE);
    ui_hud_bars         = Cvar_Get("ui_hud_bars", "1", CVAR_ARCHIVE);
    ui_hud_show_map     = Cvar_Get("ui_hud_show_map", "1", CVAR_ARCHIVE);
    ui_hud_show_extras  = Cvar_Get("ui_hud_show_extras", "1", CVAR_ARCHIVE);
    ui_hud_custom       = Cvar_Get("ui_hud_custom", "", CVAR_ARCHIVE);
    ui_chat_mode        = Cvar_Get("ui_chat_mode", "1", CVAR_ARCHIVE);
    ui_chat_pos         = Cvar_Get("ui_chat_pos", "auto", CVAR_ARCHIVE);
    ui_chat_lines       = Cvar_Get("ui_chat_lines", "6", CVAR_ARCHIVE);
    ui_chat_time        = Cvar_Get("ui_chat_time", "10", CVAR_ARCHIVE);
    ui_chat_width       = Cvar_Get("ui_chat_width", "standard", CVAR_ARCHIVE);
    ui_chat_timestamps  = Cvar_Get("ui_chat_timestamps", "1", CVAR_ARCHIVE);
    ui_chat_notify      = Cvar_Get("ui_chat_notify", "1", CVAR_ARCHIVE);
    ui_chat_bg          = Cvar_Get("ui_chat_bg", "auto", CVAR_ARCHIVE);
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
    ui_hud_layout->changed       = ui_visual_cvar_changed;
    ui_hud_font->changed         = ui_visual_cvar_changed;
    ui_hud_bg->changed           = ui_visual_cvar_changed;
    ui_hud_accent->changed       = ui_visual_cvar_changed;
    ui_hud_bar_style->changed    = ui_visual_cvar_changed;
    ui_hud_scale->changed        = ui_visual_cvar_changed;
    ui_hud_bars->changed         = ui_visual_cvar_changed;
    ui_hud_show_map->changed     = ui_visual_cvar_changed;
    ui_hud_show_extras->changed  = ui_visual_cvar_changed;
    ui_hud_custom->changed       = ui_visual_cvar_changed;
    ui_chat_mode->changed        = ui_visual_cvar_changed;
    ui_chat_pos->changed         = ui_visual_cvar_changed;
    ui_chat_lines->changed       = ui_visual_cvar_changed;
    ui_chat_time->changed        = ui_visual_cvar_changed;
    ui_chat_width->changed       = ui_visual_cvar_changed;
    ui_chat_timestamps->changed  = ui_visual_cvar_changed;
    ui_chat_notify->changed      = ui_visual_cvar_changed;
    ui_chat_bg->changed          = ui_visual_cvar_changed;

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
    if (ui_hud_layout)       ui_hud_layout->changed = NULL;
    if (ui_hud_font)         ui_hud_font->changed = NULL;
    if (ui_hud_bg)           ui_hud_bg->changed = NULL;
    if (ui_hud_accent)       ui_hud_accent->changed = NULL;
    if (ui_hud_bar_style)    ui_hud_bar_style->changed = NULL;
    if (ui_hud_scale)        ui_hud_scale->changed = NULL;
    if (ui_hud_bars)         ui_hud_bars->changed = NULL;
    if (ui_hud_show_map)     ui_hud_show_map->changed = NULL;
    if (ui_hud_show_extras)  ui_hud_show_extras->changed = NULL;
    if (ui_hud_custom)       ui_hud_custom->changed = NULL;
    if (ui_chat_mode)        ui_chat_mode->changed = NULL;
    if (ui_chat_pos)         ui_chat_pos->changed = NULL;
    if (ui_chat_lines)       ui_chat_lines->changed = NULL;
    if (ui_chat_time)        ui_chat_time->changed = NULL;
    if (ui_chat_width)       ui_chat_width->changed = NULL;
    if (ui_chat_timestamps)  ui_chat_timestamps->changed = NULL;
    if (ui_chat_notify)      ui_chat_notify->changed = NULL;
    if (ui_chat_bg)          ui_chat_bg->changed = NULL;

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
    // SwitchScreen already plays the profile's opening cue through host.play_sound.
    return RmlBridge_OpenScreen(g_rml, screen_name);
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

/* Paintball 2 stat indices mirrored from cgame_classic.c */
enum {
    HOST_PB2_STAT_CO2BAR       = 5,
    HOST_PB2_STAT_PAINTCOUNT   = 9,
    HOST_PB2_STAT_TEAM1        = 18,
    HOST_PB2_STAT_TEAM2        = 19,
    HOST_PB2_STAT_TEAM3        = 20,
    HOST_PB2_STAT_TEAM4        = 21,
    HOST_PB2_STAT_SCORE_T1     = 22,
    HOST_PB2_STAT_SCORE_T2     = 23,
    HOST_PB2_STAT_SCORE_T3     = 24,
    HOST_PB2_STAT_SCORE_T4     = 25,
    HOST_PB2_STAT_TIMELEFT     = 26,
    HOST_PB2_STAT_STREAK       = 29,
    HOST_PB2_STAT_ID           = 30,
};

static void Host_StripPb2Text(char *dst, size_t dst_size, const char *src, bool first_line_only)
{
    size_t out = 0;
    if (!dst || !dst_size) return;
    for (const unsigned char *p = (const unsigned char *)src; p && *p && out + 1 < dst_size; ) {
        if (*p == 136u) { /* PB2 UCHAR_COLOR + color byte */
            p++;
            if (*p) p++;
            continue;
        }
        if (*p == 133u || *p == 134u || *p == 135u) {
            p++;
            continue;
        }
        if (*p == '\n' || *p == '\r') {
            if (first_line_only) break;
            if (out > 0 && dst[out - 1] != ' ')
                dst[out++] = ' ';
            p++;
            continue;
        }
        if (*p >= 32u && *p < 127u)
            dst[out++] = (char)*p;
        p++;
    }
    while (out > 0 && dst[out - 1] == ' ') out--;
    dst[out] = '\0';
}

static const char *Host_Q2AmmoLabelFromIcon(const char *icon)
{
    if (!icon || !icon[0]) return "AMMO";
    if (Q_stristr(icon, "shells"))   return "SHELLS";
    if (Q_stristr(icon, "bullets"))  return "BULLETS";
    if (Q_stristr(icon, "grenade"))  return "GRENADES";
    if (Q_stristr(icon, "rocket"))   return "ROCKETS";
    if (Q_stristr(icon, "cells"))    return "CELLS";
    if (Q_stristr(icon, "magslug"))  return "MAG SLUGS";
    if (Q_stristr(icon, "slugs"))    return "SLUGS";
    if (Q_stristr(icon, "flechet"))  return "FLECHETTES";
    if (Q_stristr(icon, "trap"))     return "TRAPS";
    if (Q_stristr(icon, "prox"))     return "PROX";
    if (Q_stristr(icon, "tesla"))    return "TESLA";
    if (Q_stristr(icon, "rounds"))   return "ROUNDS";
    return "AMMO";
}

static const char *Host_Q2ArmorToneFromIcon(const char *icon, int armor)
{
    if (armor <= 0) return "neutral";
    if (icon && icon[0]) {
        if (Q_stristr(icon, "power"))  return "armor-power";
        if (Q_stristr(icon, "body"))   return "armor-red";
        if (Q_stristr(icon, "combat")) return "armor-yellow";
        if (Q_stristr(icon, "jacket")) return "armor-green";
    }
    return "armor";
}

static const char *Host_Q2TimerLabelFromIcon(const char *icon)
{
    if (!icon || !icon[0]) return "POWERUP";
    if (Q_stristr(icon, "quad"))     return "QUAD";
    if (Q_stristr(icon, "invuln"))   return "INVULN";
    if (Q_stristr(icon, "enviro"))   return "ENVIRO";
    if (Q_stristr(icon, "breath"))   return "REBREATHER";
    if (Q_stristr(icon, "silencer")) return "SILENCER";
    if (Q_stristr(icon, "double"))   return "DOUBLE";
    if (Q_stristr(icon, "ir"))       return "IR GOGGLES";
    if (Q_stristr(icon, "sphere"))   return "SPHERE";
    if (Q_stristr(icon, "invis"))    return "INVIS";
    return "POWERUP";
}

static const char *Host_H2ArtifactName(int idx)
{
    static const char *const kNames[H2_NUM_ARTIFACTS] = {
        "TORCH", "QUARTZ FLASK", "MYSTIC URN", "KRATER", "CHAOS DEVICE",
        "TOME OF POWER", "SUMMONING", "INVISIBILITY", "GLYPH", "BOOTS OF SPEED",
        "REPULSION", "OVINE", "RING OF FLIGHT", "FORCE CUBE", "ICON OF DEFENDER"
    };
    if (idx < 0 || idx >= H2_NUM_ARTIFACTS) return "ARTIFACT";
    return kNames[idx];
}

static bool Host_IsPb2BlockingLayout(const char *layout)
{
    if (!layout || !layout[0])
        return false;
    if (Q_stristr(layout, "MOTD") || Q_stristr(layout, "Message of the Day") ||
        Q_stristr(layout, "Score") || Q_stristr(layout, "Ping") ||
        Q_stristr(layout, "Select") || Q_stristr(layout, "Choose"))
        return true;

    const char *p = layout;
    while (*p) {
        char *tok = COM_Parse(&p);
        if (!tok[0])
            break;
        if (!Q_stricmp(tok, "client") || !Q_stricmp(tok, "ctf") ||
            !Q_stricmp(tok, "pic") || !Q_stricmp(tok, "picn") ||
            !Q_stricmp(tok, "rnum") || !Q_stricmp(tok, "anum") ||
            !Q_stricmp(tok, "hnum") || !Q_stricmp(tok, "num")) {
            return true;
        }
        if (!Q_stricmp(tok, "xv") || !Q_stricmp(tok, "yv") ||
            !Q_stricmp(tok, "xl") || !Q_stricmp(tok, "xr") ||
            !Q_stricmp(tok, "yt") || !Q_stricmp(tok, "yb") ||
            !Q_stricmp(tok, "string") || !Q_stricmp(tok, "string2") ||
            !Q_stricmp(tok, "cstring") || !Q_stricmp(tok, "cstring2") ||
            !Q_stricmp(tok, "rstring") || !Q_stricmp(tok, "rstring2") ||
            !Q_stricmp(tok, "stat_string") || !Q_stricmp(tok, "if")) {
            COM_Parse(&p);
        }
    }
    return false;
}

static void Host_ExtractPb2LayoutNotice(const char *layout, char *dst, size_t dst_size)
{
    if (!dst || !dst_size)
        return;
    dst[0] = '\0';
    if (!layout || !layout[0])
        return;

    const char *p = layout;
    while (*p) {
        char *tok = COM_Parse(&p);
        if (!tok[0])
            break;
        if (!Q_stricmp(tok, "string") || !Q_stricmp(tok, "string2") ||
            !Q_stricmp(tok, "cstring") || !Q_stricmp(tok, "cstring2") ||
            !Q_stricmp(tok, "rstring") || !Q_stricmp(tok, "rstring2")) {
            char *arg = COM_Parse(&p);
            char clean[128];
            Host_StripPb2Text(clean, sizeof(clean), arg, true);
            if (clean[0]) {
                if (dst[0])
                    Q_strlcat(dst, "\n", dst_size);
                Q_strlcat(dst, clean, dst_size);
            }
        } else if (!Q_stricmp(tok, "xv") || !Q_stricmp(tok, "yv") ||
                   !Q_stricmp(tok, "xl") || !Q_stricmp(tok, "xr") ||
                   !Q_stricmp(tok, "yt") || !Q_stricmp(tok, "yb") ||
                   !Q_stricmp(tok, "stat_string") || !Q_stricmp(tok, "if")) {
            COM_Parse(&p);
        }
    }
}

static const char *Host_Pb2TeamLabel(int stat_pic, int fallback_idx)
{
    static const char *const kFallback[4] = { "TEAM 1", "TEAM 2", "TEAM 3", "TEAM 4" };
    if (stat_pic > 0 && stat_pic < cl.csr.max_images) {
        const char *pic = cl.configstrings[cl.csr.images + stat_pic];
        if (pic && pic[0]) {
            if (Q_stristr(pic, "red") || Q_stristr(pic, "_r") || Q_stristr(pic, "pbr"))
                return "RED";
            if (Q_stristr(pic, "blue") || Q_stristr(pic, "_b") || Q_stristr(pic, "pbb"))
                return "BLUE";
            if (Q_stristr(pic, "yel") || Q_stristr(pic, "_y") || Q_stristr(pic, "pby"))
                return "YELLOW";
            if (Q_stristr(pic, "pur") || Q_stristr(pic, "_p") || Q_stristr(pic, "pbp"))
                return "PURPLE";
        }
    }
    return kFallback[(fallback_idx >= 0 && fallback_idx < 4) ? fallback_idx : 0];
}

static void Host_AddHudBadge(rml_bridge_hud_t *hud, char bufs[RML_HUD_MAX_BADGES][48],
                             const char *text, const char *tone)
{
    if (!hud || !text || !text[0] || hud->badge_count >= RML_HUD_MAX_BADGES)
        return;
    int idx = hud->badge_count++;
    Q_strlcpy(bufs[idx], text, 48);
    hud->badges[idx].text = bufs[idx];
    hud->badges[idx].tone = tone ? tone : "";
}

static void Host_SetRichSlot(rml_bridge_hud_t *hud, int idx,
                             const char *label, const char *val_text, int val_int,
                             const char *sub_text, float bar_frac, const char *tone)
{
    if (!hud || idx < 0 || idx >= RML_HUD_MAX_SLOTS) return;
    hud->slots[idx].label      = label ? label : "";
    hud->slots[idx].value_text = val_text;
    hud->slots[idx].value_int  = val_int;
    hud->slots[idx].sub_text   = sub_text ? sub_text : "";
    hud->slots[idx].bar_frac   = bar_frac;
    hud->slots[idx].tone       = tone ? tone : "";
    if (idx + 1 > hud->slot_rich_count)
        hud->slot_rich_count = idx + 1;
}

bool UI_Modern_HudActive(void)
{
    return g_hud_clearance.modern_hud_active;
}

bool UI_Modern_HudOwnsChat(void)
{
    /* Hidden suppresses the feed but still needs a classic prompt while typing. */
    return g_hud_clearance.modern_hud_active && g_hud_clearance.modern_owns_chat &&
           (!ui_chat_mode || ui_chat_mode->integer == 1);
}

void UI_Modern_GetHudClearance(fntech2_hud_clearance_t *out)
{
    if (!out) return;
    *out = g_hud_clearance;
}

bool UI_Modern_DrawHud(unsigned realtime)
{
    memset(&g_hud_clearance, 0, sizeof(g_hud_clearance));

    if (!UI_Modern_Enabled() || !ui_hud_mode)
        return false;
    if (!Q_stricmp(ui_hud_mode->string, "classic"))
        return false;
    if (UI_Modern_IsActive())
        return false;
    if (!Host_IsInGame())
        return false;

    /* Respect game-DLL / native overlay / loading / scoreboard screens cleanly */
    if (!Com_GameUsesQ1Runtime()) {
        if (Com_GameIsKingpin()) {
            if (cl.frame.ps.stats[KP_STAT_HIDE_HUD])
                return false;
        }
        if (Com_GameIsSoF()) {
            if (cl.frame.ps.stats[SOF_STAT_FLAGS] & (SOF_HUDFLAG_OBJECTIVES | SOF_HUDFLAG_SCOREBOARD))
                return false;
        }
        if (Com_GameIsAnachronox()) {
            if (cl.frame.ps.stats[ANOX_STAT_FATSTAT_OPEN])
                return false;
        }
        int lay_flags = CL_GetLayoutFlags(&cl.frame.ps);
        if (lay_flags & (LAYOUTS_INVENTORY | LAYOUTS_HELP | LAYOUTS_HIDE_HUD))
            return false;
        if (lay_flags & LAYOUTS_LAYOUT) {
            if (!Com_GameIsPaintball2() || Host_IsPb2BlockingLayout(cl.cgame_data.layout))
                return false;
        }
    } else if (q1_cl.loading || q1_cl.intermission || q1_cl.showscores || Q1_CSQC_IsActive()) {
        return false;
    }

    if (!EnsureRuntime())
        return false;

    /* Smoothed FPS & frametime tracking */
    if (cls.frametime > 0.0001f && cls.frametime < 1.0f) {
        g_hud_smooth_ft = g_hud_smooth_ft * 0.9f + cls.frametime * 0.1f;
    }
    g_hud_frames++;
    if (g_hud_last_ms == 0 || realtime < g_hud_last_ms) {
        g_hud_last_ms = realtime;
        g_hud_frames = 0;
        if (cls.frametime > 0.0001f)
            g_hud_fps = (int)(1.0f / cls.frametime + 0.5f);
    } else if (realtime >= g_hud_last_ms + 250) {
        unsigned dt = realtime - g_hud_last_ms;
        if (dt > 0 && dt < 5000 && g_hud_frames > 0)
            g_hud_fps = (int)((g_hud_frames * 1000u) / dt);
        g_hud_frames = 0;
        g_hud_last_ms = realtime;
    }

    rml_bridge_hud_t hud;
    memset(&hud, 0, sizeof(hud));
    hud.fps = g_hud_fps;
    hud.ping_ms = -1;
    hud.speed_ups = -1;
    hud.stealth_frac = -1.0f;
    hud.boss_frac = -1.0f;
    hud.split_left_count = 2;
    hud.show_hud = true;

    const bool is_comp    = !Q_stricmp(ui_hud_mode->string, "competitive");
    const bool is_minimal = !Q_stricmp(ui_hud_mode->string, "minimal");
    const bool show_extras = !ui_hud_show_extras || ui_hud_show_extras->integer != 0;

    static cvar_t *cv_alpha     = NULL;
    static cvar_t *cv_aspect    = NULL;
    static cvar_t *cv_showfps   = NULL;
    static cvar_t *cv_showft    = NULL;
    static cvar_t *cv_showspd   = NULL;
    static cvar_t *cv_showtmr   = NULL;
    static cvar_t *cv_showkills = NULL;
    static cvar_t *cv_net_telem = NULL;
    if (!cv_alpha)     cv_alpha     = Cvar_FindVar("scr_alpha");
    if (!cv_aspect)    cv_aspect    = Cvar_FindVar("scr_hud_aspect");
    if (!cv_showfps)   cv_showfps   = Cvar_FindVar("scr_showfps");
    if (!cv_showft)    cv_showft    = Cvar_FindVar("scr_showframetime");
    if (!cv_showspd)   cv_showspd   = Cvar_FindVar("scr_showspeed");
    if (!cv_showtmr)   cv_showtmr   = Cvar_FindVar("scr_showtimer");
    if (!cv_showkills) cv_showkills = Cvar_FindVar("scr_showkills");
    if (!cv_net_telem) cv_net_telem = Cvar_FindVar("scr_net_telemetry");

    hud.hud_alpha = cv_alpha ? Q_clipf(cv_alpha->value, 0.15f, 1.0f) : 1.0f;
    hud.safe_zone_frac = SCR_GetSafeZoneFrac();
    hud.demo_bar_h_px = SCR_GetDemoBarHeightPx();

    int wb_left_hud = 0, wb_right_hud = 0, wb_bot_hud = 0;
    CL_WeaponBar_GetReservedEdges(&wb_left_hud, &wb_right_hud, &wb_bot_hud);
    float hud_sc = (scr.hud_scale > 0.01f) ? scr.hud_scale : 1.0f;
    hud.weapon_bar_right_px  = (wb_right_hud > 0) ? Q_rint((float)wb_right_hud / hud_sc) : 0;
    hud.weapon_bar_bottom_px = (wb_bot_hud > 0) ? Q_rint((float)wb_bot_hud / hud_sc) : 0;

    /* Populate Retained Chat & Notification Feed + Inline Chat Input */
    char chat_in_buf[MAX_FIELD_TEXT] = "";
    con_hud_chat_view_t chat_views[RML_HUD_MAX_CHAT_LINES];
    int chat_mode_i = ui_chat_mode ? Q_clip(ui_chat_mode->integer, 0, 2) : 1;
    int chat_notify_i = ui_chat_notify ? Q_clip(ui_chat_notify->integer, 0, 2) : 1;
    bool chat_owns = (chat_mode_i == 1);
    bool notify_owns = (chat_mode_i == 1 && chat_notify_i >= 1) || (chat_mode_i == 2);
    hud.hud_owns_chat = chat_owns;
    hud.hud_owns_notify = notify_owns;
    hud.chat_show_timestamps = !ui_chat_timestamps || ui_chat_timestamps->integer != 0;
    if (ui_chat_width && !Q_stricmp(ui_chat_width->string, "compact"))
        hud.chat_width_mode = 0;
    else if (ui_chat_width && !Q_stricmp(ui_chat_width->string, "wide"))
        hud.chat_width_mode = 2;
    else
        hud.chat_width_mode = 1;
    if (ui_chat_bg && !Q_stricmp(ui_chat_bg->string, "glass"))
        hud.chat_bg_mode = 1;
    else if (ui_chat_bg && !Q_stricmp(ui_chat_bg->string, "solid"))
        hud.chat_bg_mode = 2;
    else if (ui_chat_bg && !Q_stricmp(ui_chat_bg->string, "minimal"))
        hud.chat_bg_mode = 3;
    else
        hud.chat_bg_mode = 0;

    if (chat_owns) {
        int chat_cur = 0;
        bool chat_team = false;
        if (Con_GetChatInputEx(chat_in_buf, sizeof(chat_in_buf), &chat_cur, &chat_team)) {
            hud.chat_input_open = true;
            hud.chat_input_team = chat_team;
            hud.chat_input_text = chat_in_buf;
            hud.chat_input_cursor = chat_cur;
        }
        int max_vis = ui_chat_lines ? Q_clip(ui_chat_lines->integer, 3, RML_HUD_MAX_CHAT_LINES) : 6;
        unsigned hold_ms = (ui_chat_time && ui_chat_time->integer > 0)
            ? (unsigned)Q_clip(ui_chat_time->integer, 1, 60) * 1000u
            : 0u;
        int n_chat = Con_HudChat_GetVisible(chat_notify_i, max_vis, hold_ms,
                                            hud.chat_input_open, chat_views,
                                            &hud.chat_total, &hud.chat_scroll, &hud.chat_max_scroll);
        hud.chat_line_count = n_chat;
        for (int ci = 0; ci < n_chat; ++ci) {
            hud.chat_lines[ci].timestamp = chat_views[ci].timestamp;
            hud.chat_lines[ci].text      = chat_views[ci].text;
            hud.chat_lines[ci].kind      = chat_views[ci].kind;
            hud.chat_lines[ci].alpha     = chat_views[ci].alpha;
        }
    }

    /* Scratch string buffers for structured HUD fields (stack-local, zero heap allocs) */
    char slot_val_buf[RML_HUD_MAX_SLOTS][32];
    char slot_sub_buf[RML_HUD_MAX_SLOTS][48];
    char badge_buf[RML_HUD_MAX_BADGES][48];
    char sidekick_buf[RML_HUD_MAX_SIDEKICKS][48];
    char banner1_buf[140] = "";
    char banner2_buf[140] = "";
    char boss_name_buf[80] = "";
    char boss_val_buf[32] = "";
    char cp_buf[MAX_STRING_CHARS] = "";
    char telem_fps_buf[40] = "";
    char telem_spd_buf[24] = "";
    char telem_tmr_buf[24] = "";
    char telem_kls_buf[40] = "";
    char telem_net_buf[48] = "";
    char extra_tr_buf[96] = "";
    char weapon_line_buf[128] = "";
    char map_raw[128] = "";
    char np_line[192] = "";
    char sub_bufs[4][360];
    memset(slot_val_buf, 0, sizeof(slot_val_buf));
    memset(slot_sub_buf, 0, sizeof(slot_sub_buf));
    memset(badge_buf, 0, sizeof(badge_buf));
    memset(sidekick_buf, 0, sizeof(sidekick_buf));

    /* 1. Unified Telemetry (strictly honors user cvars + Competitive clock/speed/ping) */
    bool want_fps = (cv_showfps && cv_showfps->integer != 0);
    bool want_ft  = (cv_showft && cv_showft->integer != 0);
    bool want_spd = (cv_showspd && cv_showspd->integer != 0) || is_comp;
    bool want_tmr = (cv_showtmr && cv_showtmr->integer != 0) || is_comp;
    bool want_kls = (cv_showkills && cv_showkills->integer != 0);
    bool want_net = (cv_net_telem && cv_net_telem->integer != 0 && !cls.demo.playback);

    if (want_fps || want_ft) {
        float ft_ms = g_hud_smooth_ft * 1000.0f;
        if (want_fps && want_ft)
            Q_snprintf(telem_fps_buf, sizeof(telem_fps_buf), "%d FPS  %.1fms", g_hud_fps, ft_ms);
        else if (want_fps)
            Q_snprintf(telem_fps_buf, sizeof(telem_fps_buf), "%d FPS", g_hud_fps);
        else
            Q_snprintf(telem_fps_buf, sizeof(telem_fps_buf), "%.2f ms", ft_ms);
        hud.telem_fps = telem_fps_buf;
    }

    if (want_spd) {
        float vx = Com_GameUsesQ1Runtime() ? q1_cl.velocity[0] : cl.predicted_velocity[0];
        float vy = Com_GameUsesQ1Runtime() ? q1_cl.velocity[1] : cl.predicted_velocity[1];
        int ups = (int)(sqrtf(vx * vx + vy * vy) + 0.5f);
        hud.speed_ups = ups;
        Q_snprintf(telem_spd_buf, sizeof(telem_spd_buf), "%d ups", ups);
        hud.telem_speed = telem_spd_buf;
    }

    if (want_tmr) {
        unsigned ms = Com_GameUsesQ1Runtime()
            ? (unsigned)max(0.0, q1_cl.time * 1000.0)
            : (unsigned)max(0, cl.time);
        unsigned tenths = ms / 100u;
        if (cv_showtmr && cv_showtmr->integer != 0) {
            Q_snprintf(telem_tmr_buf, sizeof(telem_tmr_buf), "%02u:%02u.%u",
                       tenths / 600u, (tenths / 10u) % 60u, tenths % 10u);
        } else {
            unsigned sec = ms / 1000u;
            Q_snprintf(telem_tmr_buf, sizeof(telem_tmr_buf), "%u:%02u", sec / 60u, sec % 60u);
        }
        hud.telem_timer = telem_tmr_buf;
        hud.clock_label = telem_tmr_buf;
    }

    if (want_kls) {
        if (Com_GameUsesQ1Runtime()) {
            Q_snprintf(telem_kls_buf, sizeof(telem_kls_buf), "K:%d/%d  S:%d/%d",
                       q1_cl.stats[Q1_STAT_MONSTERS], q1_cl.stats[Q1_STAT_TOTALMONSTERS],
                       q1_cl.stats[Q1_STAT_SECRETS], q1_cl.stats[Q1_STAT_TOTALSECRETS]);
        } else if (Com_GameIsDaikatana()) {
            Q_snprintf(telem_kls_buf, sizeof(telem_kls_buf), "K:%d/%d  S:%d/%d",
                       cl.frame.ps.stats[DK_STAT_MONSTERS_KILLED], cl.frame.ps.stats[DK_STAT_MONSTERS_TOTAL],
                       cl.frame.ps.stats[DK_STAT_SECRETS_FOUND], cl.frame.ps.stats[DK_STAT_SECRETS_TOTAL]);
        } else if (Com_GameIsSoF()) {
            Q_snprintf(telem_kls_buf, sizeof(telem_kls_buf), "K:%d/%d",
                       cl.frame.ps.stats[SOF_STAT_KILLS], cl.frame.ps.stats[SOF_STAT_TOTAL_ENEMIES]);
        } else {
            Q_snprintf(telem_kls_buf, sizeof(telem_kls_buf), "FRAGS %d", cl.frame.ps.stats[STAT_FRAGS]);
        }
        hud.telem_kills = telem_kls_buf;
    }

    if (!Com_GameUsesQ1Runtime()) {
        int ping = -1;
        if (!cls.demo.playback && cl.maxclients > 1 && cls.netchan.outgoing_sequence > 0) {
            int seq = cls.netchan.incoming_acknowledged & CMD_MASK;
            if (cl.history[seq].sent && cl.history[seq].rcvd >= cl.history[seq].sent)
                ping = (int)(cl.history[seq].rcvd - cl.history[seq].sent);
        }
        hud.ping_ms = ping;
        if (want_net) {
            const comp_net_telemetry_t *nt = CL_CompMP_GetNetTelemetry();
            int p_ms = (nt && nt->count > 0) ? nt->ping_ms : (ping >= 0 ? ping : (int)cls.measure.ping);
            int jit  = nt ? nt->jitter_ms : 0;
            int loss = nt ? nt->loss_pct : 0;
            int hz   = (nt && nt->server_hz > 0) ? nt->server_hz
                     : (cl.frametime.time > 0 ? (1000 / cl.frametime.time) : 10);
            Q_snprintf(telem_net_buf, sizeof(telem_net_buf), "%dms +/-%d %d%% %dHz",
                       p_ms, jit, loss, hz);
            hud.telem_net = telem_net_buf;
            hud.telem_net_tone = (loss >= 5 || p_ms >= 120) ? "danger"
                               : ((loss > 0 || jit >= 10 || p_ms >= 70) ? "warn" : "ok");
        } else if (is_comp && ping >= 0) {
            Q_snprintf(telem_net_buf, sizeof(telem_net_buf), "%d ms", ping);
            hud.telem_net = telem_net_buf;
            hud.telem_net_tone = (ping >= 120) ? "danger" : (ping >= 70 ? "warn" : "ok");
        }
    }

    /* 2. Now Playing & Subtitles */
    {
        char np_title[128], np_fmt[16];
        bool np_paused = false;
        float np_alpha = 0.0f;
        if (OGG_GetNowPlaying(np_title, sizeof(np_title), np_fmt, sizeof(np_fmt), &np_paused, &np_alpha) &&
            np_alpha > 0.01f) {
            if (np_fmt[0])
                Q_snprintf(np_line, sizeof(np_line), "%s %s [%s]",
                           np_paused ? "PAUSED:" : "NOW PLAYING:", np_title, np_fmt);
            else
                Q_snprintf(np_line, sizeof(np_line), "%s %s",
                           np_paused ? "PAUSED:" : "NOW PLAYING:", np_title);
            hud.now_playing = np_line;
        }
    }
    {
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
    }

    /* 3. Centerprint capture (both Q1 and Q2/licensee runtimes) */
    if (Com_GameUsesQ1Runtime()) {
        if (q1_cl.centertime_off > 0.0 && q1_cl.centerstring[0]) {
            Q_strlcpy(cp_buf, q1_cl.centerstring, sizeof(cp_buf));
            hud.centerprint_text = cp_buf;
            hud.centerprint_alpha = (q1_cl.centertime_off < 0.35)
                ? Q_clipf((float)(q1_cl.centertime_off / 0.35), 0.0f, 1.0f)
                : 1.0f;
        }
    } else {
        float cp_a = 0.0f;
        if (SCR_GetActiveCenterPrint(cp_buf, sizeof(cp_buf), &cp_a) && cp_buf[0] && cp_a > 0.01f) {
            if (Com_GameIsPaintball2()) {
                char clean_cp[MAX_STRING_CHARS];
                Host_StripPb2Text(clean_cp, sizeof(clean_cp), cp_buf, false);
                Q_strlcpy(cp_buf, clean_cp, sizeof(cp_buf));
            }
            if (cp_buf[0]) {
                hud.centerprint_text = cp_buf;
                hud.centerprint_alpha = cp_a;
            }
        }
    }

    /* 4. Map Title Toast Policy (0=Off, 1=6s Entry Toast, 2=Always) */
    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    const fntech2_game_ui_spec_t *spec = Com_GameUI_SpecById(prof ? prof->id : FNTECH2_PROFILE_INVALID);
    if (Com_GameUsesQ1Runtime()) {
        Q_strlcpy(map_raw, q1_cl.levelname[0] ? q1_cl.levelname : (prof && prof->title ? prof->title : "Quake"),
                  sizeof(map_raw));
    } else if (Com_GameIsAnachronox()) {
        const char *loc = cl.configstrings[cl.csr.general + ANOX_CS_LOCATION];
        Q_strlcpy(map_raw, (loc && loc[0]) ? loc : (cl.configstrings[CS_NAME][0] ? cl.configstrings[CS_NAME] : cl.mapname),
                  sizeof(map_raw));
    } else if (Com_GameIsPaintball2()) {
        Host_StripPb2Text(map_raw, sizeof(map_raw),
                          cl.configstrings[CS_NAME][0] ? cl.configstrings[CS_NAME] : cl.mapname,
                          true);
    } else {
        Q_strlcpy(map_raw, cl.configstrings[CS_NAME][0] ? cl.configstrings[CS_NAME] : cl.mapname,
                  sizeof(map_raw));
    }
    if (strcmp(g_hud_last_map, map_raw) != 0) {
        Q_strlcpy(g_hud_last_map, map_raw, sizeof(g_hud_last_map));
        g_hud_map_enter_ms = realtime ? realtime : 1u;
    }
    int map_mode = ui_hud_show_map ? ui_hud_show_map->integer : 1;
    if (map_raw[0] && (map_mode >= 2 || (map_mode == 1 && (realtime - g_hud_map_enter_ms) < 6000u))) {
        hud.map_label = map_raw;
    }

    /* 5. Per-Game Authentic HUD Data Population across ALL 22 profiles */
    const player_state_t *ps = &cl.frame.ps;

    if (Com_GameIsHexen2Family()) {
        int hp = q1_cl.stats[Q1_STAT_HEALTH];
        int max_hp = max(100, q1_cl.stats[H2_STAT_MAXHEALTH]);
        int pclass = q1_cl.stats[H2_STAT_PLAYERCLASS];
        int armor_pieces[4] = {
            q1_cl.stats[H2_STAT_ARMOUR1], q1_cl.stats[H2_STAT_ARMOUR2],
            q1_cl.stats[H2_STAT_ARMOUR3], q1_cl.stats[H2_STAT_ARMOUR4]
        };
        int ac = (pclass >= 1 && pclass <= 6)
            ? H2_CalcArmorValue(pclass, armor_pieces)
            : q1_cl.stats[Q1_STAT_ARMOR];
        int bmana = q1_cl.stats[H2_STAT_BLUEMANA];
        int gmana = q1_cl.stats[H2_STAT_GREENMANA];
        int max_m = max(100, q1_cl.stats[H2_STAT_MAXMANA]);

        int total_art = 0;
        int first_art = -1;
        for (int a = 0; a < H2_NUM_ARTIFACTS; ++a) {
            int cnt = q1_cl.stats[H2_STAT_CNT_FIRST + a];
            total_art += cnt;
            if (cnt > 0 && first_art < 0) first_art = a;
        }
        int cur_art = q1_cl.stats[H2_STAT_INVENTORY] - 1;
        if (cur_art < 0 || cur_art >= H2_NUM_ARTIFACTS || q1_cl.stats[H2_STAT_CNT_FIRST + cur_art] <= 0)
            cur_art = first_art;
        int cur_art_cnt = (cur_art >= 0) ? q1_cl.stats[H2_STAT_CNT_FIRST + cur_art] : 0;

        hud.health = hp; hud.armor = ac; hud.ammo = bmana;
        Host_SetRichSlot(&hud, 0, "HEALTH", NULL, hp, NULL,
                         Q_clipf((float)hp / (float)max_hp, 0.0f, 1.0f),
                         hp <= 25 ? "health-low" : (hp > max_hp ? "health-over" : "health"));
        Host_SetRichSlot(&hud, 1, "ARMOR", NULL, ac, NULL,
                         ac > 0 ? Q_clipf((float)ac / 100.0f, 0.0f, 1.0f) : -1.0f,
                         ac > 0 ? "armor-yellow" : "neutral");
        Host_SetRichSlot(&hud, 2, "BLUE MANA", NULL, bmana, NULL,
                         Q_clipf((float)bmana / (float)max_m, 0.0f, 1.0f), "mana-blue");
        Host_SetRichSlot(&hud, 3, "GREEN MANA", NULL, gmana, NULL,
                         Q_clipf((float)gmana / (float)max_m, 0.0f, 1.0f), "mana-green");
        if (cur_art >= 0) {
            Q_snprintf(slot_val_buf[4], sizeof(slot_val_buf[4]), "%d", cur_art_cnt);
            Q_strlcpy(slot_sub_buf[4], Host_H2ArtifactName(cur_art), sizeof(slot_sub_buf[4]));
        } else {
            Q_snprintf(slot_val_buf[4], sizeof(slot_val_buf[4]), "%d", total_art);
        }
        Host_SetRichSlot(&hud, 4, "ARTIFACT", slot_val_buf[4], cur_art >= 0 ? cur_art_cnt : total_art,
                         slot_sub_buf[4], -1.0f, "accent");

        if (pclass >= 1 && pclass <= 6) {
            int lvl = max(1, q1_cl.stats[H2_STAT_LEVEL]);
            Q_snprintf(extra_tr_buf, sizeof(extra_tr_buf), "%s  LV.%d  XP %d",
                       Com_GameUI_HexenClassName(pclass), lvl, q1_cl.stats[H2_STAT_EXPERIENCE]);
            hud.top_right_extra = extra_tr_buf;
        }
        if (q1_cl.h2_tome_time > q1_cl.time) {
            char tb[32];
            Q_snprintf(tb, sizeof(tb), "TOME %ds", (int)(q1_cl.h2_tome_time - q1_cl.time));
            Host_AddHudBadge(&hud, badge_buf, tb, "gold");
        }
        if (q1_cl.stats[H2_STAT_FLIGHT_T] > 0)
            Host_AddHudBadge(&hud, badge_buf, "FLIGHT", "info");
        if (q1_cl.stats[H2_STAT_WATER_T] > 0)
            Host_AddHudBadge(&hud, badge_buf, "WATER BREATHING", "emerald");
        if (q1_cl.stats[H2_STAT_REGEN_T] > 0)
            Host_AddHudBadge(&hud, badge_buf, "REGENERATION", "emerald");

        if (Com_GameIsHexenWorld()) {
            const hw_siege_state_t *siege = HW_CL_GetSiegeState();
            if (siege && siege->active) {
                double mt = max(0.0, q1_cl.time + siege->server_time_offset);
                int sec = (siege->timelimit_sec > 0) ? max(0, siege->timelimit_sec - (int)mt) : (int)mt;
                if (siege->fraglimit > 0) {
                    Q_snprintf(banner1_buf, sizeof(banner1_buf),
                               "SIEGE  %02d:%02d   DEF LOSS:%d/%d   ATT LOSS:%d/%d",
                               sec / 60, sec % 60, siege->def_losses, siege->fraglimit,
                               siege->att_losses, siege->fraglimit);
                } else {
                    Q_snprintf(banner1_buf, sizeof(banner1_buf),
                               "SIEGE  %02d:%02d   DEF LOSS:%d   ATT LOSS:%d",
                               sec / 60, sec % 60, siege->def_losses, siege->att_losses);
                }
                hud.banner_line1 = banner1_buf;
            }
        }
    } else if (Com_GameUsesQ1Runtime()) {
        int hp = q1_cl.stats[Q1_STAT_HEALTH];
        int ar = q1_cl.stats[Q1_STAT_ARMOR];
        int am = q1_cl.stats[Q1_STAT_AMMO];
        int items = q1_cl.items;
        hud.health = hp; hud.armor = ar; hud.ammo = am;

        Host_SetRichSlot(&hud, 0, "HEALTH", NULL, hp, NULL,
                         Q_clipf((float)hp / 100.0f, 0.0f, 1.0f),
                         hp <= 25 ? "health-low" : (hp > 100 ? "health-over" : "health"));

        if (items & Q1_IT_INVULNERABILITY) {
            Host_SetRichSlot(&hud, 1, "ARMOR", "666", 666, "PENTAGRAM", 1.0f, "armor-power");
        } else {
            const char *atone = (items & Q1_IT_ARMOR3) ? "armor-red"
                              : ((items & Q1_IT_ARMOR2) ? "armor-yellow"
                              : ((items & Q1_IT_ARMOR1) ? "armor-green" : "neutral"));
            float amax = (items & Q1_IT_ARMOR3) ? 200.0f : ((items & Q1_IT_ARMOR2) ? 150.0f : 100.0f);
            Host_SetRichSlot(&hud, 1, "ARMOR", NULL, ar, NULL,
                             ar > 0 ? Q_clipf((float)ar / amax, 0.0f, 1.0f) : -1.0f, atone);
        }

        const char *albl = "AMMO";
        if (items & Q1_IT_SHELLS)       albl = "SHELLS";
        else if (items & Q1_IT_NAILS)   albl = "NAILS";
        else if (items & Q1_IT_ROCKETS) albl = "ROCKETS";
        else if (items & Q1_IT_CELLS)   albl = "CELLS";
        const char *wname = "";
        switch (q1_cl.stats[Q1_STAT_ACTIVEWEAPON]) {
        case Q1_IT_AXE:               wname = "AXE"; break;
        case Q1_IT_SHOTGUN:           wname = "SHOTGUN"; break;
        case Q1_IT_SUPER_SHOTGUN:     wname = "SUPER SHOTGUN"; break;
        case Q1_IT_NAILGUN:           wname = "NAILGUN"; break;
        case Q1_IT_SUPER_NAILGUN:     wname = "SUPER NAILGUN"; break;
        case Q1_IT_GRENADE_LAUNCHER:  wname = "GRENADE LAUNCHER"; break;
        case Q1_IT_ROCKET_LAUNCHER:   wname = "ROCKET LAUNCHER"; break;
        case Q1_IT_LIGHTNING:         wname = "THUNDERBOLT"; break;
        default: break;
        }
        bool is_axe = (q1_cl.stats[Q1_STAT_ACTIVEWEAPON] == Q1_IT_AXE);
        Host_SetRichSlot(&hud, 2, albl, is_axe ? "--" : NULL, am, wname, -1.0f,
                         (!is_axe && am <= 10) ? "ammo-low" : "ammo");

        if (items & Q1_IT_QUAD)            Host_AddHudBadge(&hud, badge_buf, "QUAD DAMAGE", "info");
        if (items & Q1_IT_INVULNERABILITY) Host_AddHudBadge(&hud, badge_buf, "PENTAGRAM", "danger");
        if (items & Q1_IT_INVISIBILITY)    Host_AddHudBadge(&hud, badge_buf, "RING OF SHADOWS", "accent");
        if (items & Q1_IT_SUIT)            Host_AddHudBadge(&hud, badge_buf, "BIOSUIT", "emerald");
        if (items & Q1_IT_KEY1)            Host_AddHudBadge(&hud, badge_buf, "SILVER KEY", "silver");
        if (items & Q1_IT_KEY2)            Host_AddHudBadge(&hud, badge_buf, "GOLD KEY", "gold");

        char runes[32] = "";
        for (int r = 0; r < 4; ++r) {
            if (items & (1 << (28 + r))) {
                char tok[10];
                Q_snprintf(tok, sizeof(tok), "%sR%d", runes[0] ? " " : "RUNES ", r + 1);
                Q_strlcat(runes, tok, sizeof(runes));
            }
        }
        if (runes[0]) Host_AddHudBadge(&hud, badge_buf, runes, "gold");

        static const struct { int bit; const char *tag; } kQ1Weaps[] = {
            { Q1_IT_SHOTGUN, "2:SG" }, { Q1_IT_SUPER_SHOTGUN, "3:SSG" },
            { Q1_IT_NAILGUN, "4:NG" }, { Q1_IT_SUPER_NAILGUN, "5:SNG" },
            { Q1_IT_GRENADE_LAUNCHER, "6:GL" }, { Q1_IT_ROCKET_LAUNCHER, "7:RL" },
            { Q1_IT_LIGHTNING, "8:LG" },
        };
        int actw = q1_cl.stats[Q1_STAT_ACTIVEWEAPON];
        for (size_t i = 0; i < q_countof(kQ1Weaps); ++i) {
            if (items & kQ1Weaps[i].bit) {
                char seg[16];
                if (actw == kQ1Weaps[i].bit)
                    Q_snprintf(seg, sizeof(seg), "%s[%s]", weapon_line_buf[0] ? "  " : "", kQ1Weaps[i].tag);
                else
                    Q_snprintf(seg, sizeof(seg), "%s%s", weapon_line_buf[0] ? "  " : "", kQ1Weaps[i].tag);
                Q_strlcat(weapon_line_buf, seg, sizeof(weapon_line_buf));
            }
        }
        if (weapon_line_buf[0]) hud.weapon_line = weapon_line_buf;

        if (q1_cl.maxclients > 1 && q1_cl.viewentity >= 1 && q1_cl.viewentity <= Q1_MAX_SCOREBOARD) {
            Q_snprintf(extra_tr_buf, sizeof(extra_tr_buf), "FRAGS %d",
                       q1_cl.scores[q1_cl.viewentity - 1].frags);
            hud.top_right_extra = extra_tr_buf;
        }
    } else if (Com_GameIsAnachronox()) {
        static const char *const kChars[ANOX_CHAR_COUNT] = {
            "Boots", "PAL-18", "Stiletto", "Grumpos", "Rho", "Democratus", "Paco"
        };
        static const char *const kMysTech[4] = {
            "Heal Aura", "Firebolt", "Cryo Shard", "Ion Surge"
        };
        int pcount = Q_clip(ps->stats[ANOX_STAT_PARTY_COUNT], 1, 3);
        int leader = ps->stats[ANOX_STAT_LEADER_ID];
        hud.health = ps->stats[ANOX_STAT_P0_HP];
        hud.armor  = ps->stats[ANOX_STAT_P0_NRG];
        hud.ammo   = pcount;
        hud.party_count = pcount;
        for (int i = 0; i < pcount; ++i) {
            int base = ANOX_STAT_P0_ID + i * 6;
            int cid  = Q_clip(ps->stats[base + 0], 0, ANOX_CHAR_COUNT - 1);
            hud.party[i].name      = kChars[cid];
            hud.party[i].hp        = ps->stats[base + 1];
            hud.party[i].max_hp    = max(1, (int)ps->stats[base + 2]);
            hud.party[i].nrg       = ps->stats[base + 3];
            hud.party[i].max_nrg   = max(1, (int)ps->stats[base + 4]);
            hud.party[i].level     = max(1, (int)ps->stats[base + 5]);
            hud.party[i].is_leader = (cid == leader);
        }
        Host_SetRichSlot(&hud, 0, "HEALTH", NULL, hud.health, NULL, -1.0f, "health");
        Host_SetRichSlot(&hud, 1, "NRG", NULL, hud.armor, NULL, -1.0f, "mana-blue");
        Host_SetRichSlot(&hud, 2, "PARTY", NULL, pcount, NULL, -1.0f, "accent");

        Q_snprintf(extra_tr_buf, sizeof(extra_tr_buf), "$%d   HPx%d   %s",
                   ps->stats[ANOX_STAT_MONEY], ps->stats[ANOX_STAT_POTIONS],
                   kMysTech[ps->stats[ANOX_STAT_MYSTECH] & 3]);
        hud.top_right_extra = extra_tr_buf;

        if (ps->stats[ANOX_STAT_IN_COMBAT]) {
            const char *en = cl.configstrings[cl.csr.general + ANOX_CS_ENEMY_NAME];
            if (en && en[0]) {
                int ehp = ps->stats[ANOX_STAT_ENEMY_HP];
                int emx = max(1, (int)ps->stats[ANOX_STAT_ENEMY_MAXHP]);
                Q_strlcpy(boss_name_buf, en, sizeof(boss_name_buf));
                Q_snprintf(boss_val_buf, sizeof(boss_val_buf), "%d / %d", ehp, emx);
                hud.boss_name = boss_name_buf;
                hud.boss_value_text = boss_val_buf;
                hud.boss_frac = Q_clipf((float)ehp / (float)emx, 0.0f, 1.0f);
            }
        }
        if (ps->stats[ANOX_STAT_DIALOGUE_ACTIVE]) {
            const char *spk = cl.configstrings[cl.csr.general + ANOX_CS_DLG_SPEAKER];
            const char *l1  = cl.configstrings[cl.csr.general + ANOX_CS_DLG_LINE1];
            const char *l2  = cl.configstrings[cl.csr.general + ANOX_CS_DLG_LINE2];
            if (l1 && l1[0]) {
                hud.dialogue_speaker = (spk && spk[0]) ? spk : "Fatima";
                hud.dialogue_line1 = l1;
                hud.dialogue_line2 = (l2 && l2[0]) ? l2 : NULL;
            }
        } else {
            const char *pr = cl.configstrings[cl.csr.general + ANOX_CS_PROMPT];
            if (pr && pr[0]) hud.interact_prompt = pr;
        }
    } else if (Com_GameIsSoF()) {
        int hp = ps->stats[SOF_STAT_HEALTH];
        int ar = ps->stats[SOF_STAT_ARMOR];
        int clip = ps->stats[SOF_STAT_CLIP];
        int res  = ps->stats[SOF_STAT_RESERVE];
        int wid  = ps->stats[SOF_STAT_WEAPON];
        int iid  = ps->stats[SOF_STAT_ITEM];
        int icnt = ps->stats[SOF_STAT_ITEM_COUNT];
        int noise = Q_clip(ps->stats[SOF_STAT_NOISE], 0, 100);
        int flags = ps->stats[SOF_STAT_FLAGS];
        int hzone = ps->stats[SOF_STAT_HITZONE];
        const sof_weapon_def_t *wdef = SoF_GetWeaponDef((sof_weapon_id_t)wid);

        hud.health = hp; hud.armor = ar; hud.ammo = clip;
        Host_SetRichSlot(&hud, 0, "HEALTH", NULL, hp, NULL,
                         Q_clipf((float)hp / 100.0f, 0.0f, 1.0f),
                         hp <= 25 ? "health-low" : "health");
        Host_SetRichSlot(&hud, 1, "KEVLAR", NULL, ar, NULL,
                         ar > 0 ? Q_clipf((float)ar / 100.0f, 0.0f, 1.0f) : -1.0f,
                         ar > 0 ? "armor-yellow" : "neutral");
        if (wdef && !wdef->uses_ammo) {
            Q_strlcpy(slot_val_buf[2], "MELEE", sizeof(slot_val_buf[2]));
        } else {
            Q_snprintf(slot_val_buf[2], sizeof(slot_val_buf[2]), "%d / %d", clip, res);
        }
        if (wdef && wdef->short_name)
            Q_strlcpy(slot_sub_buf[2], wdef->short_name, sizeof(slot_sub_buf[2]));
        Host_SetRichSlot(&hud, 2, "AMMO", slot_val_buf[2], clip, slot_sub_buf[2],
                         (wdef && wdef->clip_size > 0) ? Q_clipf((float)clip / (float)wdef->clip_size, 0.0f, 1.0f) : -1.0f,
                         (wdef && wdef->uses_ammo && clip <= 2) ? "ammo-low" : "ammo");

        if (iid > SOF_ITEM_NONE && iid < SOF_ITEM_COUNT && icnt > 0) {
            const char *iname = SoF_ItemName((sof_item_id_t)iid);
            Host_SetRichSlot(&hud, 3, "EQUIP", NULL, icnt, iname ? iname : "", -1.0f, "accent");
        }

        hud.stealth_label = "NOISE";
        hud.stealth_frac = (float)noise / 100.0f;

        if (flags & SOF_HUDFLAG_RELOADING) Host_AddHudBadge(&hud, badge_buf, "RELOADING", "warn");
        if (flags & SOF_HUDFLAG_NVG)       Host_AddHudBadge(&hud, badge_buf, "NVG ACTIVE", "emerald");
        if (flags & SOF_HUDFLAG_SCOPE)     Host_AddHudBadge(&hud, badge_buf, "SCOPED", "info");
        if (hzone > SOF_HITZONE_NONE) {
            const char *hzn = SoF_HitZoneName((sof_hitzone_t)hzone);
            if (hzn && hzn[0]) {
                char hb[32];
                Q_snprintf(hb, sizeof(hb), "HIT: %s", hzn);
                Host_AddHudBadge(&hud, badge_buf, hb, hzone == SOF_HITZONE_HEAD ? "danger" : "warn");
            }
        }
        if (ps->stats[SOF_STAT_TOTAL_ENEMIES] > 0) {
            Q_snprintf(extra_tr_buf, sizeof(extra_tr_buf), "HOSTILES %d/%d",
                       ps->stats[SOF_STAT_KILLS], ps->stats[SOF_STAT_TOTAL_ENEMIES]);
            hud.top_right_extra = extra_tr_buf;
        }
    } else if (Com_GameIsPaintball2()) {
        int co2 = Q_clip(ps->stats[HOST_PB2_STAT_CO2BAR], 0, 100);
        int streak = ps->stats[HOST_PB2_STAT_STREAK];
        int paint = ps->stats[HOST_PB2_STAT_PAINTCOUNT];
        int frags = ps->stats[STAT_FRAGS];
        hud.health = co2; hud.armor = streak; hud.ammo = paint;

        Q_snprintf(slot_val_buf[0], sizeof(slot_val_buf[0]), "%d%%", co2);
        Host_SetRichSlot(&hud, 0, "CO2", slot_val_buf[0], co2, NULL,
                         (float)co2 / 100.0f, co2 <= 20 ? "health-low" : "armor-power");
        Host_SetRichSlot(&hud, 1, "STREAK", NULL, streak, NULL, -1.0f, "accent");
        Host_SetRichSlot(&hud, 2, "PAINT", NULL, paint, NULL, -1.0f,
                         paint <= 15 ? "ammo-low" : "ammo");
        Host_SetRichSlot(&hud, 3, "FRAGS", NULL, frags, NULL, -1.0f, "cash");

        static const int pb2_team_stats[4] = {
            HOST_PB2_STAT_TEAM1, HOST_PB2_STAT_TEAM2, HOST_PB2_STAT_TEAM3, HOST_PB2_STAT_TEAM4
        };
        static const int pb2_score_stats[4] = {
            HOST_PB2_STAT_SCORE_T1, HOST_PB2_STAT_SCORE_T2, HOST_PB2_STAT_SCORE_T3, HOST_PB2_STAT_SCORE_T4
        };
        int active_teams = 0;
        banner1_buf[0] = '\0';
        for (int ti = 0; ti < 4; ++ti) {
            int pic_idx = ps->stats[pb2_team_stats[ti]];
            int sc = ps->stats[pb2_score_stats[ti]];
            if (pic_idx > 0 || sc != 0) {
                char seg[32];
                Q_snprintf(seg, sizeof(seg), "%s%s %d",
                           active_teams > 0 ? "   |   " : "",
                           Host_Pb2TeamLabel(pic_idx, ti), sc);
                Q_strlcat(banner1_buf, seg, sizeof(banner1_buf));
                active_teams++;
            }
        }
        int time_cs = ps->stats[HOST_PB2_STAT_TIMELEFT];
        char timestr[48] = "";
        if (time_cs > 0 && time_cs < cl.csr.end && cl.configstrings[time_cs][0]) {
            Host_StripPb2Text(timestr, sizeof(timestr), cl.configstrings[time_cs], true);
        }
        if (active_teams > 0) {
            hud.banner_line1 = banner1_buf;
            if (timestr[0]) {
                Q_snprintf(banner2_buf, sizeof(banner2_buf), "TIME  %s", timestr);
                hud.banner_line2 = banner2_buf;
            }
        } else if (timestr[0]) {
            Q_snprintf(banner1_buf, sizeof(banner1_buf), "TIME  %s", timestr);
            hud.banner_line1 = banner1_buf;
        }
        if (!hud.centerprint_text && (CL_GetLayoutFlags(ps) & LAYOUTS_LAYOUT) && cl.cgame_data.layout[0]) {
            Host_ExtractPb2LayoutNotice(cl.cgame_data.layout, cp_buf, sizeof(cp_buf));
            if (cp_buf[0]) {
                hud.centerprint_text = cp_buf;
                hud.centerprint_alpha = 1.0f;
            }
        }
        int id_cs = ps->stats[HOST_PB2_STAT_ID];
        if (id_cs > 0 && id_cs < cl.csr.end && cl.configstrings[id_cs][0]) {
            char id_clean[48];
            Host_StripPb2Text(id_clean, sizeof(id_clean), cl.configstrings[id_cs], true);
            if (id_clean[0])
                Host_AddHudBadge(&hud, badge_buf, id_clean, "info");
        }
    } else if (Com_GameIsKingpin()) {
        int hp = ps->stats[KP_STAT_HEALTH];
        int a1 = ps->stats[KP_STAT_ARMOR1], a2 = ps->stats[KP_STAT_ARMOR2], a3 = ps->stats[KP_STAT_ARMOR3];
        int ar = a1 + a2 + a3;
        int am = ps->stats[KP_STAT_AMMO];
        int clip = ps->stats[KP_STAT_CLIP];
        int cash = ps->stats[KP_STAT_CASH];
        hud.health = hp; hud.armor = ar; hud.ammo = am;

        Host_SetRichSlot(&hud, 0, "HEALTH", NULL, hp, NULL,
                         Q_clipf((float)hp / 100.0f, 0.0f, 1.0f),
                         hp <= 25 ? "health-low" : "health");
        if (ar > 0)
            Q_snprintf(slot_sub_buf[1], sizeof(slot_sub_buf[1]), "H:%d B:%d L:%d", a1, a2, a3);
        Host_SetRichSlot(&hud, 1, "ARMOR", NULL, ar, slot_sub_buf[1],
                         ar > 0 ? Q_clipf((float)ar / 300.0f, 0.0f, 1.0f) : -1.0f,
                         ar > 0 ? "armor-yellow" : "neutral");
        if (clip > 0)
            Q_snprintf(slot_val_buf[2], sizeof(slot_val_buf[2]), "%d / %d", clip, am);
        else
            Q_snprintf(slot_val_buf[2], sizeof(slot_val_buf[2]), "%d", am);
        Host_SetRichSlot(&hud, 2, "AMMO", slot_val_buf[2], am, NULL, -1.0f,
                         (am <= 5 && clip <= 2) ? "ammo-low" : "ammo");
        Q_snprintf(slot_val_buf[3], sizeof(slot_val_buf[3]), "$%d", cash);
        if (cl.maxclients > 1 && ps->stats[KP_STAT_BAGCASH] > 0)
            Q_snprintf(slot_sub_buf[3], sizeof(slot_sub_buf[3]), "BAG $%d", ps->stats[KP_STAT_BAGCASH]);
        Host_SetRichSlot(&hud, 3, "CASH", slot_val_buf[3], cash, slot_sub_buf[3], -1.0f, "cash");

        if (cl.maxclients <= 1) {
            if (ps->stats[KP_STAT_HUD_HIRE1] > 0) {
                Q_snprintf(sidekick_buf[0], sizeof(sidekick_buf[0]), "HIRELING 1  %d%%", ps->stats[KP_STAT_HUD_HIRE1]);
                hud.sidekick_lines[0] = sidekick_buf[0];
            }
            if (ps->stats[KP_STAT_HUD_HIRE2] > 0) {
                Q_snprintf(sidekick_buf[1], sizeof(sidekick_buf[1]), "HIRELING 2  %d%%", ps->stats[KP_STAT_HUD_HIRE2]);
                hud.sidekick_lines[1] = sidekick_buf[1];
            }
        } else {
            Q_snprintf(extra_tr_buf, sizeof(extra_tr_buf), "FRAGS %d", ps->stats[KP_STAT_FRAGS]);
            hud.top_right_extra = extra_tr_buf;
        }
    } else if (Com_GameIsSiN()) {
        int hp = ps->stats[SIN_STAT_HEALTH];
        int ar = ps->stats[SIN_STAT_ARMOR];
        int ah = ps->stats[SIN_STAT_ARMOR_HEAD], ab = ps->stats[SIN_STAT_ARMOR_BODY], al = ps->stats[SIN_STAT_ARMOR_LEGS];
        int am = ps->stats[SIN_STAT_AMMO];
        int clip = ps->stats[SIN_STAT_CLIPAMMO];
        hud.health = hp; hud.armor = ar; hud.ammo = am;

        Host_SetRichSlot(&hud, 0, "HEALTH", NULL, hp, NULL,
                         Q_clipf((float)hp / 100.0f, 0.0f, 1.0f),
                         hp <= 25 ? "health-low" : "health");
        if (ar > 0 || ah > 0 || ab > 0 || al > 0)
            Q_snprintf(slot_sub_buf[1], sizeof(slot_sub_buf[1]), "H:%d B:%d L:%d", ah, ab, al);
        Host_SetRichSlot(&hud, 1, "ARMOR", NULL, ar, slot_sub_buf[1],
                         ar > 0 ? Q_clipf((float)ar / 200.0f, 0.0f, 1.0f) : -1.0f,
                         ar > 0 ? "armor-yellow" : "neutral");
        if (clip > 0 && clip < 999)
            Q_snprintf(slot_val_buf[2], sizeof(slot_val_buf[2]), "%d / %d", clip, am);
        else
            Q_snprintf(slot_val_buf[2], sizeof(slot_val_buf[2]), "%d", am);
        Host_SetRichSlot(&hud, 2, "AMMO", slot_val_buf[2], am, NULL, -1.0f,
                         (am <= 5 && clip <= 2) ? "ammo-low" : "ammo");

        if (ps->stats[SIN_STAT_POWERUPTIMER] > 0) {
            char pb[32];
            Q_snprintf(pb, sizeof(pb), "POWERUP %ds", ps->stats[SIN_STAT_POWERUPTIMER]);
            Host_AddHudBadge(&hud, badge_buf, pb, "info");
        }
        if (ps->stats[SIN_STAT_SELECTED_AMOUNT] > 0) {
            int sname = ps->stats[SIN_STAT_SELECTED_NAME];
            const char *lbl = (sname > 0 && sname < MAX_MAX_CONFIGSTRINGS && cl.configstrings[sname][0])
                ? cl.configstrings[sname] : "ITEM";
            char ib[48];
            Q_snprintf(ib, sizeof(ib), "%s x%d", lbl, ps->stats[SIN_STAT_SELECTED_AMOUNT]);
            Host_AddHudBadge(&hud, badge_buf, ib, "accent");
        }
        if (ps->stats[SIN_STAT_EXITSIGN] > 0)
            Host_AddHudBadge(&hud, badge_buf, "EXIT AVAILABLE", "emerald");
    } else if (Com_GameIsHeretic2()) {
        int hp   = ps->stats[1];
        int offm = (ps->stats[2] > 0) ? ps->stats[3] : 0;
        int defm = (ps->stats[34] > 0) ? ps->stats[35] : 0;
        hud.health = hp; hud.armor = defm; hud.ammo = offm;

        Host_SetRichSlot(&hud, 0, "HEALTH", NULL, hp, NULL,
                         Q_clipf((float)hp / 100.0f, 0.0f, 1.0f),
                         hp <= 25 ? "health-low" : "health");
        Host_SetRichSlot(&hud, 1, "DEF. MANA", NULL, defm, NULL,
                         Q_clipf((float)defm / 100.0f, 0.0f, 1.0f), "mana-green");
        Host_SetRichSlot(&hud, 2, "OFF. MANA", NULL, offm, NULL,
                         Q_clipf((float)offm / 100.0f, 0.0f, 1.0f), "mana-blue");
    } else if (Com_GameIsDaikatana()) {
        int hp = ps->stats[STAT_HEALTH];
        int ar = ps->stats[STAT_ARMOR];
        int am = ps->stats[STAT_AMMO];
        int max_hp = max(100, (int)ps->stats[DK_STAT_MAX_HEALTH]);
        int max_ar = max(100, (int)ps->stats[DK_STAT_MAX_ARMOR]);
        int ep = Q_clip(ps->stats[DK_STAT_EPISODE], 1, 4);
        int wid = ps->stats[DK_STAT_WEAPON_ID];
        int wslot = ps->stats[DK_STAT_WEAPON_SLOT];
        uint32_t owned = ((uint32_t)(uint16_t)ps->stats[DK_STAT_WEAPONS_LO]) |
                         (((uint32_t)(uint16_t)ps->stats[DK_STAT_WEAPONS_HI]) << 16);
        const dk_weapon_static_t *winfo = DK_GetStaticWeaponInfo(wid);
        bool is_melee = (am < 0) || (winfo && winfo->fire_mode == DK_FIRE_MELEE);

        hud.health = hp; hud.armor = ar; hud.ammo = max(0, am);
        Host_SetRichSlot(&hud, 0, "HEALTH", NULL, hp, NULL,
                         Q_clipf((float)hp / (float)max_hp, 0.0f, 1.0f),
                         hp <= 25 ? "health-low" : "health");
        Host_SetRichSlot(&hud, 1, "ARMOR", NULL, ar, NULL,
                         ar > 0 ? Q_clipf((float)ar / (float)max_ar, 0.0f, 1.0f) : -1.0f,
                         ar > 0 ? "armor-yellow" : "neutral");
        if (winfo && winfo->display_name)
            Q_strlcpy(slot_sub_buf[2], winfo->display_name, sizeof(slot_sub_buf[2]));
        Host_SetRichSlot(&hud, 2, "AMMO", is_melee ? "INF" : NULL, max(0, am), slot_sub_buf[2], -1.0f,
                         (!is_melee && am <= 5) ? "ammo-low" : "ammo");

        if (ps->stats[DK_STAT_BOOST_POINTS] > 0) {
            Q_snprintf(extra_tr_buf, sizeof(extra_tr_buf), "EP%d  LV.%d  XP %d  GEMS %d  +%d BOOST",
                       ep, ps->stats[DK_STAT_XP_LEVEL], ps->stats[DK_STAT_XP],
                       ps->stats[DK_STAT_SAVEGEMS], ps->stats[DK_STAT_BOOST_POINTS]);
        } else {
            Q_snprintf(extra_tr_buf, sizeof(extra_tr_buf), "EP%d  LV.%d  XP %d  GEMS %d",
                       ep, ps->stats[DK_STAT_XP_LEVEL], ps->stats[DK_STAT_XP],
                       ps->stats[DK_STAT_SAVEGEMS]);
        }
        hud.top_right_extra = extra_tr_buf;

        static const char *const kSkCmd[3] = { "FOLLOW", "STAY", "ATTACK" };
        const char *cmd_tag = kSkCmd[Q_clip(ps->stats[DK_STAT_SIDEKICK_CMD], 0, 2)];
        int sk_idx = 0;
        if (ps->stats[DK_STAT_SUPERFLY_HP] > 0) {
            Q_snprintf(sidekick_buf[sk_idx], sizeof(sidekick_buf[sk_idx]),
                       "SUPERFLY  HP %d  [%s]", ps->stats[DK_STAT_SUPERFLY_HP], cmd_tag);
            hud.sidekick_lines[sk_idx] = sidekick_buf[sk_idx];
            sk_idx++;
        }
        if (ps->stats[DK_STAT_MIKIKO_HP] > 0 && sk_idx < RML_HUD_MAX_SIDEKICKS) {
            Q_snprintf(sidekick_buf[sk_idx], sizeof(sidekick_buf[sk_idx]),
                       "MIKIKO  HP %d  [%s]", ps->stats[DK_STAT_MIKIKO_HP], cmd_tag);
            hud.sidekick_lines[sk_idx] = sidekick_buf[sk_idx];
        }

        for (int s = 0; s < 7; ++s) {
            int sw = (s == 6) ? DK_WEAP_DAIKATANA : DK_FindWeaponForEpisodeSlot(ep, s);
            if (sw > 0 && (owned & (1u << sw))) {
                char seg[16];
                if (s == wslot)
                    Q_snprintf(seg, sizeof(seg), "%s[%d]", weapon_line_buf[0] ? " " : "", s + 1);
                else
                    Q_snprintf(seg, sizeof(seg), "%s%d", weapon_line_buf[0] ? " " : "", s + 1);
                Q_strlcat(weapon_line_buf, seg, sizeof(weapon_line_buf));
            }
        }
        if (weapon_line_buf[0]) hud.weapon_line = weapon_line_buf;
    } else if (Com_GameIsBlendo()) {
        hud.health = ps->stats[STAT_HEALTH];
        Host_SetRichSlot(&hud, 0, "HEALTH", NULL, hud.health, NULL,
                         Q_clipf((float)hud.health / 100.0f, 0.0f, 1.0f), "health");
        hud.hide_vitals = true;
    } else {
        int hp = ps->stats[STAT_HEALTH];
        int ar = ps->stats[STAT_ARMOR];
        int am = ps->stats[STAT_AMMO];
        hud.health = hp; hud.armor = ar; hud.ammo = am;

        const char *armor_icon = (ps->stats[STAT_ARMOR_ICON] > 0 && ps->stats[STAT_ARMOR_ICON] < cl.csr.max_images)
            ? cl.configstrings[cl.csr.images + ps->stats[STAT_ARMOR_ICON]] : "";
        const char *ammo_icon  = (ps->stats[STAT_AMMO_ICON] > 0 && ps->stats[STAT_AMMO_ICON] < cl.csr.max_images)
            ? cl.configstrings[cl.csr.images + ps->stats[STAT_AMMO_ICON]] : "";

        Host_SetRichSlot(&hud, 0, "HEALTH", NULL, hp, NULL,
                         Q_clipf((float)hp / 100.0f, 0.0f, 1.0f),
                         hp <= 25 ? "health-low" : (hp > 100 ? "health-over" : "health"));
        Host_SetRichSlot(&hud, 1, "ARMOR", NULL, ar, NULL,
                         ar > 0 ? Q_clipf((float)ar / 200.0f, 0.0f, 1.0f) : -1.0f,
                         Host_Q2ArmorToneFromIcon(armor_icon, ar));
        const char *ammo_lbl = Host_Q2AmmoLabelFromIcon(ammo_icon);
        bool has_ammo_icon = (ps->stats[STAT_AMMO_ICON] > 0);
        Host_SetRichSlot(&hud, 2, ammo_lbl, has_ammo_icon ? NULL : "--", am, NULL, -1.0f,
                         (has_ammo_icon && am <= 5) ? "ammo-low" : "ammo");

        if (ps->stats[STAT_TIMER] > 0 && ps->stats[STAT_TIMER_ICON] > 0 &&
            ps->stats[STAT_TIMER_ICON] < cl.csr.max_images) {
            const char *ticon = cl.configstrings[cl.csr.images + ps->stats[STAT_TIMER_ICON]];
            char tb[48];
            Q_snprintf(tb, sizeof(tb), "%s  %ds", Host_Q2TimerLabelFromIcon(ticon), ps->stats[STAT_TIMER]);
            Host_AddHudBadge(&hud, badge_buf, tb,
                             Q_stristr(ticon, "invuln") ? "danger" : (Q_stristr(ticon, "quad") ? "info" : "gold"));
        }

        int sel_item = ps->stats[STAT_SELECTED_ITEM];
        if (sel_item > 0 && sel_item < MAX_ITEMS && cl.cgame_data.inventory[sel_item] > 0 &&
            cl.csr.items + sel_item < cl.csr.end) {
            char loc_item[40] = "";
            Loc_Localize(cl.configstrings[cl.csr.items + sel_item], false, NULL, 0, loc_item, sizeof(loc_item));
            if (loc_item[0]) {
                char ib[48];
                Q_snprintf(ib, sizeof(ib), "%s x%d", loc_item, cl.cgame_data.inventory[sel_item]);
                Host_AddHudBadge(&hud, badge_buf, ib, "accent");
            }
        }

        int pick_idx = ps->stats[STAT_PICKUP_STRING];
        if (pick_idx > 0 && pick_idx < cl.csr.end && cl.configstrings[pick_idx][0]) {
            char loc_pick[44] = "";
            Loc_Localize(cl.configstrings[pick_idx], false, NULL, 0, loc_pick, sizeof(loc_pick));
            if (loc_pick[0])
                Host_AddHudBadge(&hud, badge_buf, loc_pick, "emerald");
        }

        if (cl.csr.extended) {
            int hb_val = ps->stats[STAT_HEALTH_BARS] & 0xFF;
            if (hb_val > 0) {
                int name_cs = cl.csr.general;
                const char *hb_tok = strstr(cl.configstrings[CS_STATUSBAR], "health_bars ");
                if (hb_tok) {
                    int dummy_stat = 0, parsed_cs = 0;
                    if (sscanf(hb_tok, "health_bars %d %d", &dummy_stat, &parsed_cs) == 2 &&
                        parsed_cs > 0 && parsed_cs < cl.csr.end) {
                        name_cs = parsed_cs;
                    }
                }
                if (name_cs > 0 && name_cs < cl.csr.end && cl.configstrings[name_cs][0]) {
                    Loc_Localize(cl.configstrings[name_cs], false, NULL, 0,
                                 boss_name_buf, sizeof(boss_name_buf));
                }
                if (!boss_name_buf[0])
                    Q_strlcpy(boss_name_buf, "BOSS", sizeof(boss_name_buf));
                hud.boss_name = boss_name_buf;
                hud.boss_frac = Q_clipf((float)(hb_val - 1) / 254.0f, 0.0f, 1.0f);
            }
        }

        if (CL_CompMP_DemoFreecamActive()) {
            Q_strlcpy(banner1_buf, "DEMO FREECAM", sizeof(banner1_buf));
            hud.banner_line1 = banner1_buf;
        }

        if (cl.maxclients > 1) {
            Q_snprintf(extra_tr_buf, sizeof(extra_tr_buf), "FRAGS %d", ps->stats[STAT_FRAGS]);
            hud.top_right_extra = extra_tr_buf;
        }
    }

    hud.slot_count = hud.slot_rich_count;
    for (int i = 0; i < hud.slot_rich_count && i < FNTECH2_UI_MAX_HUD_SLOTS; ++i) {
        hud.slot_labels[i] = hud.slots[i].label;
        hud.slot_values[i] = hud.slots[i].value_int;
    }

    /* Compute exact spatial clearance in logical HUD pixels for engine 2D overlays */
    const float dpi = Host_DpiScale();
    const float dp_to_hud = dpi * hud_sc;
    const float h_scale = Q_clipf(ui_hud_scale ? ui_hud_scale->value : 1.0f, 0.75f, 1.5f);
    const bool is_q1_centered_default = Com_GameUsesQ1Runtime() || Com_GameIsDaikatana() || Com_GameIsAnachronox();
    int layout_kind = FNTECH2_HUD_LAYOUT_SPLIT;
    if (is_comp) {
        layout_kind = FNTECH2_HUD_LAYOUT_COMPETITIVE;
    } else if (ui_hud_layout && !Q_stricmp(ui_hud_layout->string, "centered")) {
        layout_kind = FNTECH2_HUD_LAYOUT_CENTERED;
    } else if (ui_hud_layout && !Q_stricmp(ui_hud_layout->string, "compact")) {
        layout_kind = FNTECH2_HUD_LAYOUT_COMPACT;
    } else if (ui_hud_layout && !Q_stricmp(ui_hud_layout->string, "split")) {
        layout_kind = is_minimal ? FNTECH2_HUD_LAYOUT_MINIMAL : FNTECH2_HUD_LAYOUT_SPLIT;
    } else {
        layout_kind = is_q1_centered_default ? FNTECH2_HUD_LAYOUT_CENTERED
                    : (is_minimal ? FNTECH2_HUD_LAYOUT_MINIMAL : FNTECH2_HUD_LAYOUT_SPLIT);
    }

    if (ui_hud_custom && ui_hud_custom->string[0]) {
        if (Q_stristr(ui_hud_custom->string, "vitals=bc") || Q_stristr(ui_hud_custom->string, "ammo=bc")) {
            if (layout_kind == FNTECH2_HUD_LAYOUT_SPLIT || layout_kind == FNTECH2_HUD_LAYOUT_MINIMAL)
                layout_kind = FNTECH2_HUD_LAYOUT_CENTERED;
        }
    }

    int hud_w_cur = max(1, scr.hud_width > 0 ? scr.hud_width : Q_rint((float)r_config.width * hud_sc));
    int hud_h_cur = max(1, scr.hud_height > 0 ? scr.hud_height : Q_rint((float)r_config.height * hud_sc));
    aspect_crop_rect_t hr = Aspect_CalcHudViewportRect(
        hud_w_cur, hud_h_cur, (cv_aspect && cv_aspect->string[0]) ? cv_aspect->string : "auto");

    int tl_dp = 0;
    if (hud.map_label && hud.map_label[0]) tl_dp += 28;
    if (show_extras && !is_minimal && hud.stealth_frac >= 0.0f) tl_dp += 44;
    if (show_extras && !is_minimal) {
        if (hud.sidekick_lines[0] && hud.sidekick_lines[0][0]) tl_dp += 26;
        if (hud.sidekick_lines[1] && hud.sidekick_lines[1][0]) tl_dp += 26;
    }

    int tr_dp = 0;
    if (hud.telem_fps || hud.telem_speed || hud.telem_timer || hud.telem_kills || hud.telem_net) tr_dp += 28;
    if (show_extras && !is_minimal && hud.top_right_extra && hud.top_right_extra[0]) tr_dp += 26;
    if (!is_comp && hud.now_playing && hud.now_playing[0]) tr_dp += 26;

    int stat_h_dp = hud.hide_vitals ? 0
                  : (hud.party_count > 0 ? 74
                  : (layout_kind == FNTECH2_HUD_LAYOUT_COMPACT ? 46
                  : (is_minimal ? 52 : (int)(66.0f * h_scale))));

    g_hud_clearance.modern_hud_active     = true;
    g_hud_clearance.modern_owns_telemetry = true;
    g_hud_clearance.modern_owns_net_pill  = true;
    g_hud_clearance.modern_owns_chat      = (chat_mode_i != 0);
    g_hud_clearance.modern_owns_notify    = notify_owns;
    g_hud_clearance.layout_mode           = layout_kind;
    g_hud_clearance.safe_pad_x            = Q_rint((float)hr.width * hud.safe_zone_frac);
    g_hud_clearance.safe_pad_y            = Q_rint((float)hr.height * hud.safe_zone_frac);
    g_hud_clearance.demo_bar_h            = Q_rint((float)hud.demo_bar_h_px * hud_sc);
    g_hud_clearance.top_left_h            = (tl_dp > 0) ? Q_rint((float)(tl_dp + 12) * dp_to_hud) : 0;
    g_hud_clearance.top_right_h           = (tr_dp > 0) ? Q_rint((float)(tr_dp + 12) * dp_to_hud) : 0;

    if (stat_h_dp > 0) {
        int card_hud_h = Q_rint((float)(stat_h_dp + 14) * dp_to_hud);
        if (layout_kind == FNTECH2_HUD_LAYOUT_SPLIT || layout_kind == FNTECH2_HUD_LAYOUT_MINIMAL) {
            int left_n = (hud.slot_rich_count <= 1)
                ? hud.slot_rich_count
                : min(hud.slot_rich_count, max(1, hud.split_left_count));
            int right_n = max(0, hud.slot_rich_count - left_n);
            int card_w_dp = (int)(126.0f * h_scale);
            g_hud_clearance.bottom_left_h   = card_hud_h;
            g_hud_clearance.bottom_left_w   = (left_n > 0)
                ? Q_rint((float)(left_n * card_w_dp + max(0, left_n - 1) * 10 + 22) * dp_to_hud) : 0;
            g_hud_clearance.bottom_right_h  = (right_n > 0) ? card_hud_h : 0;
            g_hud_clearance.bottom_right_w  = (right_n > 0)
                ? Q_rint((float)(right_n * card_w_dp + max(0, right_n - 1) * 10 + 22) * dp_to_hud) : 0;
            g_hud_clearance.bottom_center_h = 0;
        } else if (layout_kind == FNTECH2_HUD_LAYOUT_COMPETITIVE) {
            g_hud_clearance.bottom_left_h   = 0;
            g_hud_clearance.bottom_left_w   = 0;
            g_hud_clearance.bottom_right_h  = 0;
            g_hud_clearance.bottom_right_w  = 0;
            g_hud_clearance.bottom_center_h = 0;
        } else {
            g_hud_clearance.bottom_left_h   = 0;
            g_hud_clearance.bottom_left_w   = 0;
            g_hud_clearance.bottom_right_h  = 0;
            g_hud_clearance.bottom_right_w  = 0;
            g_hud_clearance.bottom_center_h = card_hud_h;
        }
    }

    /* Account for visible Retained Chat & Notification box in corner clearances */
    if (hud.hud_owns_chat && (hud.chat_line_count > 0 || hud.chat_input_open || hud.chat_scroll > 0)) {
        int chat_h_dp = 14 + hud.chat_line_count * 22 + (hud.chat_input_open ? 34 : 0) +
                        ((hud.chat_input_open || hud.chat_scroll > 0) ? 20 : 0);
        int chat_hud_h = Q_rint((float)(chat_h_dp + 8) * dp_to_hud);
        const char *cp = ui_chat_pos ? ui_chat_pos->string : "auto";
        const char *cust = ui_hud_custom ? ui_hud_custom->string : "";
        bool chat_tl = !Q_stricmp(cp, "tl") || !Q_stricmp(cp, "top_left") || Q_stristr(cust, "chat=tl");
        bool chat_br = !Q_stricmp(cp, "br") || !Q_stricmp(cp, "bottom_right") || Q_stristr(cust, "chat=br");
        bool chat_mid = !Q_stricmp(cp, "ml") || !Q_stricmp(cp, "mid_left") ||
                        !Q_stricmp(cp, "mr") || !Q_stricmp(cp, "mid_right") ||
                        Q_stristr(cust, "chat=ml") || Q_stristr(cust, "chat=mr");
        if (chat_tl) {
            g_hud_clearance.top_left_h += chat_hud_h;
        } else if (chat_br) {
            g_hud_clearance.bottom_right_h += chat_hud_h;
        } else if (!chat_mid) {
            g_hud_clearance.bottom_left_h += chat_hud_h;
        }
    }

    (void)spec;
    RmlBridge_Resize(g_rml, r_config.width, r_config.height, dpi);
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

bool UI_Modern_OwnsPointer(void)
{
    if (cls.key_dest & KEY_CONSOLE)
        return Con_WantsPointer();
    return (cls.key_dest & KEY_MENU) && UI_Modern_IsActive();
}

void UI_Modern_DrawOverlays(void)
{
    if (!g_rml)
        return;
    if (!RmlBridge_IsOskActive(g_rml) && !RmlBridge_IsMenuOpen(g_rml) && !RmlBridge_IsConsoleActive(g_rml))
        return;
    RmlBridge_Resize(g_rml, r_config.width, r_config.height, Host_DpiScale());
    R_SetScale(1.0f);
    R_SetClipRect(NULL);
    RmlBridge_RenderOsk(g_rml);
    R_SetClipRect(NULL);

    // Draw once, above the player preview, console and on-screen keyboard.
    bool inside = IN_IsPointerInWindow() && cls.active == ACT_ACTIVATED && !Com_IsHeadless();
    bool drawn = UI_Modern_OwnsPointer() && RmlBridge_RenderPointer(g_rml, inside);
    IN_SetRetainedCursorDrawn(inside && drawn);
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
