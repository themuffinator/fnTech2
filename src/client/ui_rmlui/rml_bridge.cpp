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

#include "rml_bridge.h"
#include "rml_runtime.hpp"

#include <RmlUi/Core/Input.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

using namespace fntech2::ui;

static_assert(sizeof(Vertex2D) == sizeof(rml_bridge_vertex_t), "Vertex layout mismatch");

/* Key constants mirrored from inc/client/keys.h so this TU stays free of engine C headers */
enum {
    EK_BACKSPACE        = 8,
    EK_TAB              = 9,
    EK_ENTER            = 13,
    EK_ESCAPE           = 27,
    EK_SPACE            = 32,
    EK_DEL              = 127,
    EK_UPARROW          = 128,
    EK_DOWNARROW        = 129,
    EK_LEFTARROW        = 130,
    EK_RIGHTARROW       = 131,
    EK_F1               = 135,
    EK_F12              = 146,
    EK_INS              = 147,
    EK_PGDN             = 148,
    EK_PGUP             = 149,
    EK_HOME             = 150,
    EK_END              = 151,
    EK_KP_ENTER         = 169,
    EK_MOUSE1           = 200,
    EK_MOUSE2           = 201,
    EK_MOUSE3           = 202,
    EK_MWHEELDOWN       = 210,
    EK_MWHEELUP         = 211,
    EK_PAD0_FIRST       = 300,
    EK_PAD0_SOUTH       = 300,
    EK_PAD0_EAST        = 301,
    EK_PAD0_WEST        = 302,
    EK_PAD0_NORTH       = 303,
    EK_PAD0_BACK        = 304,
    EK_PAD0_START       = 306,
    EK_PAD0_LEFTSHOULDER  = 309,
    EK_PAD0_RIGHTSHOULDER = 310,
    EK_PAD0_DPAD_UP     = 311,
    EK_PAD0_DPAD_DOWN   = 312,
    EK_PAD0_DPAD_LEFT   = 313,
    EK_PAD0_DPAD_RIGHT  = 314,
    EK_PAD0_LEFTSTICK_UP    = 317,
    EK_PAD0_LEFTSTICK_DOWN  = 318,
    EK_PAD0_LEFTSTICK_LEFT  = 319,
    EK_PAD0_LEFTSTICK_RIGHT = 320,
    EK_PAD0_LAST        = 330,
};

int TranslateEngineKey(int key, bool &is_gamepad)
{
    is_gamepad = (key >= EK_PAD0_FIRST && key <= EK_PAD0_LAST);

    switch (key) {
    case EK_BACKSPACE:          return Rml::Input::KI_BACK;
    case EK_TAB:                return Rml::Input::KI_TAB;
    case EK_ENTER:              return Rml::Input::KI_RETURN;
    case EK_KP_ENTER:           return Rml::Input::KI_NUMPADENTER;
    case EK_ESCAPE:             return Rml::Input::KI_ESCAPE;
    case EK_SPACE:              return Rml::Input::KI_SPACE;
    case EK_DEL:                return Rml::Input::KI_DELETE;
    case EK_UPARROW:            return Rml::Input::KI_UP;
    case EK_DOWNARROW:          return Rml::Input::KI_DOWN;
    case EK_LEFTARROW:          return Rml::Input::KI_LEFT;
    case EK_RIGHTARROW:         return Rml::Input::KI_RIGHT;
    case EK_INS:                return Rml::Input::KI_INSERT;
    case EK_HOME:               return Rml::Input::KI_HOME;
    case EK_END:                return Rml::Input::KI_END;
    case EK_PGUP:               return Rml::Input::KI_PRIOR;
    case EK_PGDN:               return Rml::Input::KI_NEXT;

    /* Standardized SDL3 gamepad navigation */
    case EK_PAD0_SOUTH:         return Rml::Input::KI_RETURN;
    case EK_PAD0_EAST:
    case EK_PAD0_BACK:
    case EK_PAD0_START:         return Rml::Input::KI_ESCAPE;
    case EK_PAD0_DPAD_UP:
    case EK_PAD0_LEFTSTICK_UP:  return Rml::Input::KI_UP;
    case EK_PAD0_DPAD_DOWN:
    case EK_PAD0_LEFTSTICK_DOWN:return Rml::Input::KI_DOWN;
    case EK_PAD0_DPAD_LEFT:
    case EK_PAD0_LEFTSTICK_LEFT:return Rml::Input::KI_LEFT;
    case EK_PAD0_DPAD_RIGHT:
    case EK_PAD0_LEFTSTICK_RIGHT:return Rml::Input::KI_RIGHT;
    case EK_PAD0_LEFTSHOULDER:  return Rml::Input::KI_PRIOR;
    case EK_PAD0_RIGHTSHOULDER: return Rml::Input::KI_NEXT;
    default:
        break;
    }

    if (key >= EK_F1 && key <= EK_F12) {
        return Rml::Input::KI_F1 + (key - EK_F1);
    }
    if (key >= '0' && key <= '9') {
        return Rml::Input::KI_0 + (key - '0');
    }
    if (key >= 'a' && key <= 'z') {
        return Rml::Input::KI_A + (key - 'a');
    }
    if (key >= 'A' && key <= 'Z') {
        return Rml::Input::KI_A + (key - 'A');
    }
    return Rml::Input::KI_UNKNOWN;
}

HostCallbacks BuildCallbacks(rml_bridge_host_t h)
{
    HostCallbacks cb;

    cb.get_time_sec = [h]() -> double {
        return h.get_time_sec ? h.get_time_sec() : 0.0;
    };
    cb.log = [h](int level, const char *msg) {
        if (h.log && msg) h.log(level, msg);
    };
    cb.get_cvar = [h](const char *name) -> std::string {
        if (!h.get_cvar || !name) return {};
        char buf[512];
        buf[0] = '\0';
        const char *res = h.get_cvar(name, buf, sizeof(buf));
        return res ? std::string(res) : std::string();
    };
    cb.set_cvar = [h](const char *name, const char *val) {
        if (h.set_cvar && name && val) h.set_cvar(name, val);
    };
    cb.exec_cmd = [h](const char *cmd) {
        if (h.exec_cmd && cmd) h.exec_cmd(cmd);
    };
    cb.get_profile_key = [h]() -> std::string {
        const char *s = h.get_profile_key ? h.get_profile_key() : nullptr;
        return s ? std::string(s) : std::string("q2");
    };
    cb.get_profile_title = [h]() -> std::string {
        const char *s = h.get_profile_title ? h.get_profile_title() : nullptr;
        return s ? std::string(s) : std::string("Quake II");
    };
    cb.get_renderer_name = [h]() -> std::string {
        const char *s = h.get_renderer_name ? h.get_renderer_name() : nullptr;
        return s ? std::string(s) : std::string("opengl");
    };
    cb.get_version_string = [h]() -> std::string {
        const char *s = h.get_version_string ? h.get_version_string() : nullptr;
        return s ? std::string(s) : std::string("fnTech2");
    };
    cb.get_active_game_dir = [h]() -> std::string {
        const char *s = h.get_active_game_dir ? h.get_active_game_dir() : nullptr;
        return s ? std::string(s) : std::string("baseq2");
    };
    cb.is_in_game = [h]() -> bool {
        return h.is_in_game ? h.is_in_game() : false;
    };
    cb.vulkan_compiled = [h]() -> bool {
        return h.vulkan_compiled ? h.vulkan_compiled() : false;
    };
    cb.get_clipboard = [h]() -> std::string {
        if (!h.get_clipboard) return {};
        char *p = h.get_clipboard();
        if (!p) return {};
        std::string out(p);
        if (h.free_clipboard) h.free_clipboard(p);
        return out;
    };
    cb.set_clipboard = [h](const std::string &text) {
        if (h.set_clipboard) h.set_clipboard(text.c_str());
    };
    cb.load_vfs_file = [h](const std::string &vpath, std::string &out) -> bool {
        if (!h.load_vfs_file) return false;
        uint8_t *data = nullptr;
        size_t len = 0;
        if (!h.load_vfs_file(vpath.c_str(), &data, &len) || !data) return false;
        out.assign(reinterpret_cast<const char *>(data), len);
        if (h.free_vfs_file) h.free_vfs_file(data);
        return true;
    };
    cb.on_close_menu = [h]() {
        if (h.on_close_menu) h.on_close_menu();
    };
    cb.on_switch_classic = [h]() {
        if (h.on_switch_classic) h.on_switch_classic();
    };
    cb.play_sound = [h](const std::string &sound) {
        if (h.play_sound && !sound.empty()) h.play_sound(sound.c_str());
    };

    cb.compile_geometry = [h](const Vertex2D *verts, uint32_t nverts,
                              const uint32_t *indices, uint32_t nindices) -> uint32_t {
        if (!h.compile_geometry) return 0;
        return h.compile_geometry(reinterpret_cast<const rml_bridge_vertex_t *>(verts),
                                  nverts, indices, nindices);
    };
    cb.render_geometry = [h](uint32_t geom, float tx, float ty, const float *transform_4x4,
                             uint32_t texture, bool premul, const RectPx *scissor) {
        if (!h.render_geometry) return;
        rml_bridge_rect_t r{};
        const rml_bridge_rect_t *rp = nullptr;
        if (scissor) {
            r.left = scissor->left;
            r.top = scissor->top;
            r.right = scissor->right;
            r.bottom = scissor->bottom;
            rp = &r;
        }
        h.render_geometry(geom, tx, ty, transform_4x4, texture, premul, rp);
    };
    cb.release_geometry = [h](uint32_t geom) {
        if (h.release_geometry) h.release_geometry(geom);
    };
    cb.create_texture = [h](const uint8_t *rgba, int w, int h_px) -> uint32_t {
        return h.create_texture ? h.create_texture(rgba, w, h_px) : 0;
    };
    cb.load_texture = [h](const std::string &source, int &out_w, int &out_h) -> uint32_t {
        return h.load_texture ? h.load_texture(source.c_str(), &out_w, &out_h) : 0;
    };
    cb.release_texture = [h](uint32_t tex) {
        if (h.release_texture) h.release_texture(tex);
    };

    cb.fetch_maps = [h]() -> std::vector<MapItem> {
        std::vector<MapItem> out;
        if (h.enum_maps) {
            h.enum_maps([](const char *title, const char *bsp,
                           const char *types, const char *levelshot, void *ctx) {
                auto *vec = static_cast<std::vector<MapItem> *>(ctx);
                if (bsp && *bsp) {
                    MapItem item;
                    item.title = (title && *title) ? title : bsp;
                    item.bsp = bsp;
                    item.types = types ? types : "";
                    item.levelshot = levelshot ? levelshot : "";
                    vec->push_back(std::move(item));
                }
            }, &out);
        }
        return out;
    };
    cb.fetch_saves = [h]() -> std::vector<SaveItem> {
        std::vector<SaveItem> out;
        if (h.enum_saves) {
            h.enum_saves([](const char *slot, const char *label, const char *comment,
                            bool occupied, bool writable, bool deletable, void *ctx) {
                auto *vec = static_cast<std::vector<SaveItem> *>(ctx);
                if (slot && *slot) {
                    SaveItem item;
                    item.slot = slot;
                    item.label = (label && *label) ? label : slot;
                    item.comment = comment ? comment : "Empty";
                    item.occupied = occupied;
                    item.writable = writable;
                    item.deletable = deletable;
                    vec->push_back(std::move(item));
                }
            }, &out);
        }
        return out;
    };
    cb.fetch_demos = [h]() -> std::vector<DemoItem> {
        std::vector<DemoItem> out;
        if (h.enum_demos) {
            h.enum_demos([](const char *name, const char *ext, void *ctx) {
                auto *vec = static_cast<std::vector<DemoItem> *>(ctx);
                if (name && *name) {
                    vec->push_back(DemoItem{ name, ext ? ext : "" });
                }
            }, &out);
        }
        return out;
    };
    cb.fetch_mods = [h]() -> std::vector<ModItem> {
        std::vector<ModItem> out;
        if (h.enum_mods) {
            h.enum_mods([](const char *title, const char *dir, void *ctx) {
                auto *vec = static_cast<std::vector<ModItem> *>(ctx);
                if (dir && *dir) {
                    vec->push_back(ModItem{ title ? title : dir, dir });
                }
            }, &out);
        }
        return out;
    };
    cb.fetch_player_models = [h]() -> std::vector<std::string> {
        std::vector<std::string> out;
        if (h.enum_player_models) {
            h.enum_player_models([](const char *model, void *ctx) {
                auto *vec = static_cast<std::vector<std::string> *>(ctx);
                if (model && *model) vec->emplace_back(model);
            }, &out);
        }
        return out;
    };
    cb.fetch_player_skins = [h](const std::string &model) -> std::vector<std::string> {
        std::vector<std::string> out;
        if (h.enum_player_skins) {
            h.enum_player_skins(model.c_str(), [](const char *skin, void *ctx) {
                auto *vec = static_cast<std::vector<std::string> *>(ctx);
                if (skin && *skin) vec->emplace_back(skin);
            }, &out);
        }
        return out;
    };
    cb.fetch_audio_devices = [h]() -> std::vector<std::string> {
        std::vector<std::string> out;
        if (h.enum_audio_devices) {
            h.enum_audio_devices([](const char *dev, void *ctx) {
                auto *vec = static_cast<std::vector<std::string> *>(ctx);
                if (dev && *dev) vec->emplace_back(dev);
            }, &out);
        }
        return out;
    };
    cb.fetch_displays = [h]() -> std::vector<std::pair<int, std::string>> {
        std::vector<std::pair<int, std::string>> out;
        if (h.enum_displays) {
            h.enum_displays([](int index, const char *label, void *ctx) {
                auto *vec = static_cast<std::vector<std::pair<int, std::string>> *>(ctx);
                vec->emplace_back(index, (label && *label) ? std::string(label) : ("Display " + std::to_string(index + 1)));
            }, &out);
        }
        return out;
    };
    cb.get_now_playing = [h](bool &out_paused) -> std::string {
        out_paused = false;
        if (!h.get_now_playing) return {};
        char buf[192] = { 0 };
        if (!h.get_now_playing(buf, sizeof(buf), &out_paused))
            return {};
        return std::string(buf);
    };
    cb.fetch_gamepads = [h]() -> std::vector<std::pair<int, std::string>> {
        std::vector<std::pair<int, std::string>> out;
        if (h.enum_gamepads) {
            h.enum_gamepads([](int index, const char *name, void *ctx) {
                auto *vec = static_cast<std::vector<std::pair<int, std::string>> *>(ctx);
                vec->emplace_back(index, (name && *name) ? std::string(name) : std::string("Controller"));
            }, &out);
        }
        return out;
    };
    cb.get_gamepad_telemetry = [h](GamepadTelemetry &out) -> bool {
        if (!h.get_gamepad_telemetry) return false;
        rml_bridge_gamepad_telemetry_t raw{};
        if (!h.get_gamepad_telemetry(&raw)) return false;
        out.connected = raw.connected;
        out.connected_count = raw.connected_count;
        out.active_index = raw.active_index;
        out.active_name = raw.active_name;
        out.prompt_family = raw.prompt_family;
        out.battery_label = raw.battery_label;
        out.has_gyro = raw.has_gyro;
        out.has_accel = raw.has_accel;
        out.has_trigger_rumble = raw.has_trigger_rumble;
        out.has_led = raw.has_led;
        out.gyro_active = raw.gyro_active;
        out.gyro_calibrating = raw.gyro_calibrating;
        out.gyro_calibrated = raw.gyro_calibrated;
        out.gyro_cal_progress = raw.gyro_cal_progress;
        out.gyro_stability_dps = raw.gyro_stability_dps;
        out.gyro_yaw_dps = raw.gyro_yaw_dps;
        out.gyro_pitch_dps = raw.gyro_pitch_dps;
        out.left_x = raw.left_x;
        out.left_y = raw.left_y;
        out.right_x = raw.right_x;
        out.right_y = raw.right_y;
        out.rumble_low = raw.rumble_low;
        out.rumble_high = raw.rumble_high;
        out.rumble_lt = raw.rumble_lt;
        out.rumble_rt = raw.rumble_rt;
        out.rumble_dampen = raw.rumble_dampen;
        return true;
    };
    cb.request_server_refresh = [h]() {
        if (h.request_server_refresh) h.request_server_refresh();
    };

    return cb;
}

} // namespace

extern "C" {

void *RmlBridge_Create(const rml_bridge_host_t *host, int width, int height, float dpi_scale)
{
    if (!host) return nullptr;
    auto *rt = new RmlRuntime(BuildCallbacks(*host));
    if (!rt->Init(width, height, dpi_scale)) {
        delete rt;
        return nullptr;
    }
    return rt;
}

void RmlBridge_Destroy(void *handle)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    delete rt;
}

void RmlBridge_Resize(void *handle, int width, int height, float dpi_scale)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->Resize(width, height, dpi_scale);
    }
}

bool RmlBridge_OpenScreen(void *handle, const char *screen)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    if (!rt || !screen || !*screen) return false;
    return rt->OpenScreen(screen);
}

void RmlBridge_SetSettingsTab(void *handle, int tab)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->SetSettingsTab(tab);
    }
}

void RmlBridge_CloseMenu(void *handle)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->CloseMenu();
    }
}

bool RmlBridge_IsMenuOpen(void *handle)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    return rt ? rt->IsMenuOpen() : false;
}

bool RmlBridge_IsOpaque(void *handle)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    return rt ? rt->IsOpaque() : false;
}

void RmlBridge_Tick(void *handle, double now_sec)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->Tick(now_sec);
    }
}

void RmlBridge_RenderMenu(void *handle)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->RenderMenu();
    }
}

void RmlBridge_RenderHud(void *handle, const rml_bridge_hud_t *hud)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    if (!rt || !hud) return;
    HudSnapshot snap;
    snap.health = hud->health;
    snap.armor = hud->armor;
    snap.ammo = hud->ammo;
    snap.fps = hud->fps;
    snap.map_label = hud->map_label ? hud->map_label : "";
    snap.now_playing = hud->now_playing ? hud->now_playing : "";
    snap.subtitle_line = hud->subtitle_line ? hud->subtitle_line : "";
    snap.show_hud = hud->show_hud;
    rt->RenderHud(snap);
}

void RmlBridge_OnMouseMove(void *handle, int x, int y)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->OnMouseMove(x, y);
    }
}

void RmlBridge_OnMouseButton(void *handle, int button, bool down)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->OnMouseButton(button, down);
    }
}

void RmlBridge_OnMouseWheel(void *handle, float delta_y)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->OnMouseWheel(delta_y);
    }
}

bool RmlBridge_OnEngineKey(void *handle, int engine_key, bool shift, bool ctrl, bool alt, bool down)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    if (!rt || !rt->IsMenuOpen()) return false;

    if (engine_key == EK_MOUSE1) {
        rt->OnMouseButton(0, down);
        return true;
    }
    if (engine_key == EK_MOUSE2) {
        rt->OnMouseButton(1, down);
        return true;
    }
    if (engine_key == EK_MOUSE3) {
        rt->OnMouseButton(2, down);
        return true;
    }
    if (engine_key == EK_MWHEELUP) {
        if (down) rt->OnMouseWheel(-1.0f);
        return true;
    }
    if (engine_key == EK_MWHEELDOWN) {
        if (down) rt->OnMouseWheel(1.0f);
        return true;
    }

    int mods = 0;
    if (shift) mods |= Rml::Input::KM_SHIFT;
    if (ctrl) mods |= Rml::Input::KM_CTRL;
    if (alt) mods |= Rml::Input::KM_ALT;

    bool is_gamepad = false;
    int rml_key = TranslateEngineKey(engine_key, is_gamepad);
    if (rml_key == Rml::Input::KI_UNKNOWN) return false;
    return rt->OnKeyEvent(rml_key, mods, down, is_gamepad);
}

void RmlBridge_OnChar(void *handle, uint32_t codepoint)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->OnCharEvent(codepoint);
    }
}

void RmlBridge_ClearServers(void *handle)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->ClearServers();
    }
}

void RmlBridge_AddOrUpdateServer(void *handle, const char *name, const char *map,
                                 const char *players, const char *address,
                                 int num_players, int max_players, int ping)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    if (!rt) return;
    ServerItem item;
    item.name = name ? name : "";
    item.map = map ? map : "";
    item.players = players ? players : "";
    item.address = address ? address : "";
    item.num_players = num_players;
    item.max_players = max_players;
    item.ping = ping;
    rt->AddOrUpdateServer(item);
}

void RmlBridge_SyncFromCvars(void *handle)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->SyncFromCvars();
    }
}

bool RmlBridge_IsPlayerPreviewActive(void *handle, rml_bridge_rect_t *out_rect,
                                     char *out_model, size_t model_sz,
                                     char *out_skin, size_t skin_sz)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    if (!rt || !rt->IsPlayerPreviewActive()) return false;
    if (out_rect) {
        RectPx r = rt->PlayerPreviewRectPx();
        out_rect->left = r.left;
        out_rect->top = r.top;
        out_rect->right = r.right;
        out_rect->bottom = r.bottom;
    }
    if (out_model && model_sz > 0) {
        std::string m = rt->SelectedPlayerModel();
        std::snprintf(out_model, model_sz, "%s", m.c_str());
    }
    if (out_skin && skin_sz > 0) {
        std::string s = rt->SelectedPlayerSkin();
        std::snprintf(out_skin, skin_sz, "%s", s.c_str());
    }
    return true;
}

size_t RmlBridge_FormatPerfJson(void *handle, char *buf, size_t buf_size)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    if (!rt || !buf || buf_size == 0) return 0;
    std::string json = rt->FormatPerfJson();
    int n = std::snprintf(buf, buf_size, "%s", json.c_str());
    return n > 0 ? static_cast<size_t>(n) : 0;
}

} // extern "C"
