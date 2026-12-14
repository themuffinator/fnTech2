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
#include "client/gamepad.h"
#include "client/save_ui.h"
#include "client/ui_modern.h"
#include "client/presets.h"
#include "client/video.h"
#include "common/arena.h"
#include "common/aspect.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/mapdb.h"
#include "common/net/net.h"
#include "q1/q1_client.h"
#include "q1/q1_csqc.h"
#include "server/server.h"
#include "system/system.h"
#include "rml_bridge.h"

#if USE_RMLUI

static void     *g_rml;
static uint32_t g_tex_seq;
static bool     g_initialized;
static bool     g_syncing_backend;
static uint32_t g_perf_frame_counter;
static int      g_hud_fps = 60;
static unsigned g_hud_last_ms;
static int      g_hud_frames;
static unsigned g_last_audio_dev_gen;
static unsigned g_last_gamepad_gen;
static uint32_t g_last_save_gen;

static cvar_t   *ui_backend;
static cvar_t   *ui_rmlui;
static cvar_t   *ui_hud_mode;
static cvar_t   *ui_text_scale;
static cvar_t   *ui_reduced_motion;
static cvar_t   *ui_reduced_flashing;
static cvar_t   *ui_opaque_backing;
static cvar_t   *ui_high_contrast;
static cvar_t   *ui_prompt_style;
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
    if (vid && vid->get_dpi_scale) {
        int s = vid->get_dpi_scale();
        if (s >= 1 && s <= 8)
            return (float)s;
    }
    return 1.0f;
}

static bool ModernModeWanted(void)
{
    if (!ui_backend)
        return false;
    return !Q_stricmp(ui_backend->string, "modern") ||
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

static bool Host_IsInGame(void)
{
    if (Com_GameUsesQ1Runtime())
        return Q1_CL_IsActive();
    return cls.state == ca_active;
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

static void Host_OnCloseMenu(void)
{
    if (g_rml)
        RmlBridge_CloseMenu(g_rml);
    Key_SetDest(Key_GetDest() & ~KEY_MENU);
}

static void Host_OnSwitchClassic(void)
{
    Cvar_Set("ui_backend", "classic");
    UI_OpenMenu(cls.state == ca_active ? UIMENU_GAME : UIMENU_MAIN);
}

static void Host_PlaySound(const char *sound)
{
    if (!sound || !*sound) return;
    if (Com_GameUsesQ1Runtime()) return;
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

static uint32_t Host_CreateTexture(const uint8_t *rgba, int w, int h)
{
    if (!rgba || w <= 0 || h <= 0) return 0;
    char name[64];
    Q_snprintf(name, sizeof(name), "**rml_tex_%u**", ++g_tex_seq);
    qhandle_t handle = R_RegisterRawImage(
        name, w, h, (byte *)rgba, IT_PIC,
        (imageflags_t)(IF_PERMANENT | IF_NOSCRAP | IF_NO_COLOR_ADJUST | IF_EXACT | IF_LINEAR));
    return (uint32_t)handle;
}

static uint32_t Host_LoadTexture(const char *source, int *out_w, int *out_h)
{
    if (!source || !*source) return 0;
    const char *path = source;
    while (*path == '/' || *path == '\\')
        path++;
    if (!*path) return 0;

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
    if (tex)
        R_UnregisterImage((qhandle_t)tex);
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

static void Host_EnumSaves(void (*sink)(const char *slot, const char *label, const char *comment,
                                        bool occupied, bool writable, bool deletable, void *ctx), void *ctx)
{
    if (!sink) return;

    save_ui_snapshot_t snap;
    bool ready = SaveUI_GetSnapshot(&snap);
    g_last_save_gen = snap.generation;

    if (!ready && snap.count == 0) {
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
        const char *name = displays[i].name[0] ? displays[i].name : "Display";
        if (w > 0 && h > 0) {
            Q_snprintf(label, sizeof(label), "%d: %s (%dx%d)%s",
                       i + 1, name, w, h, displays[i].primary ? " [Primary]" : "");
        } else {
            Q_snprintf(label, sizeof(label), "%d: %s%s",
                       i + 1, name, displays[i].primary ? " [Primary]" : "");
        }
        sink(i, label, ctx);
    }
}

static void Host_EnumDemos(void (*sink)(const char *name, const char *ext, void *ctx), void *ctx)
{
    if (!sink) return;
    const char *ext = Com_GameUsesQ1Runtime() ? ".dem" : ".dm2";
    int count = 0;
    void **list = FS_ListFiles("demos", ext, 0, &count);
    if (list) {
        for (int i = 0; i < count; ++i) {
            const char *name = (const char *)list[i];
            if (name && *name) {
                sink(name, ext, ctx);
            }
        }
        FS_FreeList(list);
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
    out->rumble_low = t.rumble_low;
    out->rumble_high = t.rumble_high;
    out->rumble_lt = t.rumble_lt;
    out->rumble_rt = t.rumble_rt;
    out->rumble_dampen = t.rumble_dampen;
    return true;
}

static void Host_RequestServerRefresh(void)
{
    if (Com_GameUsesQ1Runtime()) return;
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
    host.is_in_game             = Host_IsInGame;
    host.vulkan_compiled        = Host_VulkanCompiled;
    host.get_clipboard          = Host_GetClipboard;
    host.free_clipboard         = Host_FreeClipboard;
    host.set_clipboard          = Host_SetClipboard;
    host.load_vfs_file          = Host_LoadVfsFile;
    host.free_vfs_file          = Host_FreeVfsFile;
    host.on_close_menu          = Host_OnCloseMenu;
    host.on_switch_classic      = Host_OnSwitchClassic;
    host.play_sound             = Host_PlaySound;
    host.compile_geometry       = Host_CompileGeometry;
    host.render_geometry        = Host_RenderGeometry;
    host.release_geometry       = Host_ReleaseGeometry;
    host.create_texture         = Host_CreateTexture;
    host.load_texture           = Host_LoadTexture;
    host.release_texture        = Host_ReleaseTexture;
    host.enum_maps              = Host_EnumMaps;
    host.enum_saves             = Host_EnumSaves;
    host.enum_demos             = Host_EnumDemos;
    host.enum_mods              = Host_EnumMods;
    host.enum_player_models     = Host_EnumPlayerModels;
    host.enum_player_skins      = Host_EnumPlayerSkins;
    host.enum_audio_devices     = Host_EnumAudioDevices;
    host.enum_displays          = Host_EnumDisplays;
    host.get_now_playing        = Host_GetNowPlaying;
    host.enum_gamepads          = Host_EnumGamepads;
    host.get_gamepad_telemetry  = Host_GetGamepadTelemetry;
    host.request_server_refresh = Host_RequestServerRefresh;

    g_last_audio_dev_gen = S_GetOutputDeviceListGeneration();
    g_last_gamepad_gen = IN_Gamepad_GetTopologyGeneration();

    g_rml = RmlBridge_Create(&host, r_config.width, r_config.height, Host_DpiScale());
    if (!g_rml) {
        Com_WPrintf("Modern RmlUi initialization failed; falling back to classic UI.\n");
        return false;
    }
    return true;
}

static void DestroyRuntime(void)
{
    if (g_rml) {
        RmlBridge_Destroy(g_rml);
        g_rml = NULL;
    }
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
    if (Cmd_Argc() >= 3 && !Q_stricmp(screen, "settings") && g_rml) {
        RmlBridge_SetSettingsTab(g_rml, Q_atoi(Cmd_Argv(2)));
    }
    Key_SetDest((Key_GetDest() & ~KEY_CONSOLE) | KEY_MENU);
    Con_Close(true);
}

static void UI_Profile_f(void)
{
    if (!g_rml) {
        Com_Printf("FNTECH2_UI_PERF_JSON {\"backend\":\"classic\",\"initialized\":false}\n");
        return;
    }
    char buf[512];
    if (RmlBridge_FormatPerfJson(g_rml, buf, sizeof(buf)) > 0) {
        Com_Printf("%s\n", buf);
    }
}

static const cmdreg_t c_ui_modern[] = {
    { "ui_modern_open", UI_ModernOpen_f },
    { "ui_profile", UI_Profile_f },
    { NULL, NULL }
};

void UI_Modern_Init(void)
{
    if (g_initialized)
        return;

    ui_backend          = Cvar_Get("ui_backend", "classic", CVAR_ARCHIVE);
    ui_rmlui            = Cvar_Get("ui_rmlui", "0", CVAR_ARCHIVE);
    ui_hud_mode         = Cvar_Get("ui_hud_mode", "classic", CVAR_ARCHIVE);
    ui_text_scale       = Cvar_Get("ui_text_scale", "100", CVAR_ARCHIVE);
    ui_reduced_motion   = Cvar_Get("ui_reduced_motion", "0", CVAR_ARCHIVE);
    ui_reduced_flashing = Cvar_Get("ui_reduced_flashing", "0", CVAR_ARCHIVE);
    ui_opaque_backing   = Cvar_Get("ui_opaque_backing", "0", CVAR_ARCHIVE);
    ui_high_contrast    = Cvar_Get("ui_high_contrast", "0", CVAR_ARCHIVE);
    ui_prompt_style     = Cvar_Get("ui_prompt_style", "auto", CVAR_ARCHIVE);
    ui_perf_log         = Cvar_Get("ui_perf_log", "0", 0);

    /* Reconcile startup command-line alias (+set ui_rmlui 1) with ui_backend */
    g_syncing_backend = true;
    if (ui_rmlui->integer && !ModernModeWanted()) {
        Cvar_SetByVar(ui_backend, "modern", FROM_CODE);
    } else {
        Cvar_SetByVar(ui_rmlui, ModernModeWanted() ? "1" : "0", FROM_CODE);
    }
    g_syncing_backend = false;

    ui_backend->changed          = ui_backend_changed;
    ui_rmlui->changed            = ui_rmlui_changed;
    ui_text_scale->changed       = ui_visual_cvar_changed;
    ui_reduced_motion->changed   = ui_visual_cvar_changed;
    ui_opaque_backing->changed   = ui_visual_cvar_changed;
    ui_high_contrast->changed    = ui_visual_cvar_changed;
    ui_prompt_style->changed     = ui_visual_cvar_changed;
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
    if (ui_text_scale)       ui_text_scale->changed = NULL;
    if (ui_reduced_motion)   ui_reduced_motion->changed = NULL;
    if (ui_opaque_backing)   ui_opaque_backing->changed = NULL;
    if (ui_high_contrast)    ui_high_contrast->changed = NULL;
    if (ui_prompt_style)     ui_prompt_style->changed = NULL;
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

    if (!Com_GameUsesQ1Runtime()) {
        S_StartLocalSound("misc/menu1.wav");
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
    if (!g_rml || !RmlBridge_IsMenuOpen(g_rml))
        return;
    unsigned dev_gen = S_GetOutputDeviceListGeneration();
    unsigned gp_gen = IN_Gamepad_GetTopologyGeneration();
    uint32_t save_gen = SaveUI_GetGeneration();
    if (dev_gen != g_last_audio_dev_gen || gp_gen != g_last_gamepad_gen ||
        save_gen != g_last_save_gen) {
        g_last_audio_dev_gen = dev_gen;
        g_last_gamepad_gen = gp_gen;
        g_last_save_gen = save_gen;
        RmlBridge_SyncFromCvars(g_rml);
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
        if (cl.frame.ps.stats[STAT_LAYOUTS] & (LAYOUTS_LAYOUT | LAYOUTS_INVENTORY | LAYOUTS_HELP | LAYOUTS_HIDE_HUD))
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

    char sub_buf[360];
    sub_buf[0] = '\0';
    s_subtitle_line_t sub_lines[2];
    size_t sub_count = S_Subtitles_GetVisible(sub_lines, q_countof(sub_lines));
    if (sub_count > 0) {
        const s_subtitle_line_t *latest = &sub_lines[sub_count - 1];
        if (latest->speaker[0]) {
            Q_snprintf(sub_buf, sizeof(sub_buf), "%s: %s", latest->speaker, latest->text);
        } else {
            Q_strlcpy(sub_buf, latest->text, sizeof(sub_buf));
        }
        hud.subtitle_line = sub_buf;
    }

    if (Com_GameUsesQ1Runtime()) {
        hud.health = q1_cl.stats[Q1_STAT_HEALTH];
        hud.armor = q1_cl.stats[Q1_STAT_ARMOR];
        hud.ammo = q1_cl.stats[Q1_STAT_AMMO];
        hud.map_label = q1_cl.levelname[0] ? q1_cl.levelname : "Quake";
    } else {
        hud.health = cl.frame.ps.stats[STAT_HEALTH];
        hud.armor = cl.frame.ps.stats[STAT_ARMOR];
        hud.ammo = cl.frame.ps.stats[STAT_AMMO];
        hud.map_label = cl.configstrings[CS_NAME][0] ? cl.configstrings[CS_NAME] : cl.mapname;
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
    const char *host = Info_ValueForKey(info, "hostname");
    const char *map  = Info_ValueForKey(info, "mapname");
    const char *maxc = Info_ValueForKey(info, "maxclients");
    const char *addr = NET_AdrToString(&net_from);

    if (!host || !*host) host = addr;
    if (!map || !*map) map = "unknown";
    int max_players = (maxc && *maxc) ? Q_atoi(maxc) : 0;

    char players_buf[32];
    Q_snprintf(players_buf, sizeof(players_buf), "%d/%d", status->numPlayers, max_players);

    RmlBridge_AddOrUpdateServer(g_rml, host, map, players_buf, addr,
                                status->numPlayers, max_players, 25);
}

void UI_Modern_ErrorEvent(const netadr_t *from)
{
    (void)from;
}

#endif /* USE_RMLUI */
