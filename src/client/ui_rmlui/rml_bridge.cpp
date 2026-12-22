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

#include <algorithm>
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
    EK_PAD0_GUIDE       = 305,
    EK_PAD0_START       = 306,
    EK_PAD0_LEFTSTICK_CLICK  = 307,
    EK_PAD0_RIGHTSTICK_CLICK = 308,
    EK_PAD0_LEFTSHOULDER  = 309,
    EK_PAD0_RIGHTSHOULDER = 310,
    EK_PAD0_DPAD_UP     = 311,
    EK_PAD0_DPAD_DOWN   = 312,
    EK_PAD0_DPAD_LEFT   = 313,
    EK_PAD0_DPAD_RIGHT  = 314,
    EK_PAD0_LEFTTRIGGER  = 315,
    EK_PAD0_RIGHTTRIGGER = 316,
    EK_PAD0_LEFTSTICK_UP    = 317,
    EK_PAD0_LEFTSTICK_DOWN  = 318,
    EK_PAD0_LEFTSTICK_LEFT  = 319,
    EK_PAD0_LEFTSTICK_RIGHT = 320,
    EK_PAD0_LAST        = 330,
    EK_JOY_FIRST        = 256,
    EK_JOY_LAST         = 287,
};

GamepadButton TranslateGamepadButton(int key)
{
    switch (key) {
    case EK_PAD0_SOUTH:             return GamepadButton::South;
    case EK_PAD0_EAST:              return GamepadButton::East;
    case EK_PAD0_WEST:              return GamepadButton::West;
    case EK_PAD0_NORTH:             return GamepadButton::North;
    case EK_PAD0_BACK:              return GamepadButton::Back;
    case EK_PAD0_START:             return GamepadButton::Start;
    case EK_PAD0_LEFTSTICK_CLICK:   return GamepadButton::LeftStickClick;
    case EK_PAD0_RIGHTSTICK_CLICK:  return GamepadButton::RightStickClick;
    case EK_PAD0_LEFTSHOULDER:      return GamepadButton::LeftShoulder;
    case EK_PAD0_RIGHTSHOULDER:     return GamepadButton::RightShoulder;
    case EK_PAD0_DPAD_UP:
    case EK_PAD0_LEFTSTICK_UP:      return GamepadButton::DpadUp;
    case EK_PAD0_DPAD_DOWN:
    case EK_PAD0_LEFTSTICK_DOWN:    return GamepadButton::DpadDown;
    case EK_PAD0_DPAD_LEFT:
    case EK_PAD0_LEFTSTICK_LEFT:    return GamepadButton::DpadLeft;
    case EK_PAD0_DPAD_RIGHT:
    case EK_PAD0_LEFTSTICK_RIGHT:   return GamepadButton::DpadRight;
    case EK_PAD0_LEFTTRIGGER:       return GamepadButton::LeftTrigger;
    case EK_PAD0_RIGHTTRIGGER:      return GamepadButton::RightTrigger;
    default:
        break;
    }
    /* Raw JOY1..JOY16 fallback mapping matching openQ4 JOY layout */
    if (key >= EK_JOY_FIRST && key <= EK_JOY_LAST) {
        switch (key - EK_JOY_FIRST + 1) {
        case 1:  return GamepadButton::LeftShoulder;
        case 2:  return GamepadButton::RightShoulder;
        case 3:  return GamepadButton::South;
        case 4:  return GamepadButton::East;
        case 5:  return GamepadButton::North;
        case 6:  return GamepadButton::West;
        case 7:  return GamepadButton::Start;
        case 8:  return GamepadButton::Back;
        case 9:  return GamepadButton::DpadUp;
        case 10: return GamepadButton::DpadDown;
        case 11: return GamepadButton::DpadRight;
        case 12: return GamepadButton::DpadLeft;
        case 13: return GamepadButton::LeftStickClick;
        case 14: return GamepadButton::RightStickClick;
        case 15: return GamepadButton::RightTrigger;
        case 16: return GamepadButton::LeftTrigger;
        default: break;
        }
    }
    return GamepadButton::None;
}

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
    case '/':                   return Rml::Input::KI_OEM_2;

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
    cb.get_base_game_dir = [h]() -> std::string {
        const char *s = h.get_base_game_dir ? h.get_base_game_dir() : nullptr;
        return s ? std::string(s) : std::string("baseq2");
    };
    cb.is_in_game = [h]() -> bool {
        return h.is_in_game ? h.is_in_game() : false;
    };
    cb.get_current_map_label = [h]() -> std::string {
        if (!h.get_current_map_label) return {};
        char buf[128];
        buf[0] = '\0';
        const char *res = h.get_current_map_label(buf, sizeof(buf));
        return res ? std::string(res) : std::string();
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
    cb.load_vfs_file_async = [h](const std::string &vpath, std::string &out) -> bool {
        if (!h.load_vfs_file_async) return false;
        uint8_t *data = nullptr;
        size_t len = 0;
        if (!h.load_vfs_file_async(vpath.c_str(), &data, &len) || !data) return false;
        out.assign(reinterpret_cast<const char *>(data), len);
        if (h.free_vfs_file_async) h.free_vfs_file_async(data);
        return true;
    };
    cb.vfs_file_exists = [h](const std::string &vpath) -> bool {
        return h.vfs_file_exists ? h.vfs_file_exists(vpath.c_str()) : false;
    };
    cb.extract_classic_conchars = [h](std::vector<uint8_t> &out_rgba, int &out_w, int &out_h) -> bool {
        if (!h.extract_classic_conchars) return false;
        uint8_t *rgba = nullptr;
        int w = 0, h_px = 0;
        if (!h.extract_classic_conchars(&rgba, &w, &h_px) || !rgba || w <= 0 || h_px <= 0) {
            if (rgba && h.free_classic_conchars) h.free_classic_conchars(rgba);
            return false;
        }
        out_rgba.assign(rgba, rgba + static_cast<size_t>(w) * static_cast<size_t>(h_px) * 4u);
        out_w = w;
        out_h = h_px;
        if (h.free_classic_conchars) h.free_classic_conchars(rgba);
        return true;
    };
    cb.run_preset_autodetect = [h](experience_preset_t &out_preset) -> bool {
        if (!h.run_preset_autodetect) return false;
        int pid = static_cast<int>(PRESET_INVALID);
        if (!h.run_preset_autodetect(&pid)) return false;
        out_preset = static_cast<experience_preset_t>(pid);
        return out_preset != PRESET_INVALID;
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
    cb.render_sdf_panel = [h](float x, float y, float w, float h_px,
                              float radius, float border_width,
                              uint32_t fill_rgba, uint32_t border_rgba, uint32_t glow_rgba,
                              const RectPx *scissor) {
        if (!h.render_sdf_panel) return;
        rml_bridge_rect_t r{};
        const rml_bridge_rect_t *rp = nullptr;
        if (scissor) {
            r.left = scissor->left; r.top = scissor->top;
            r.right = scissor->right; r.bottom = scissor->bottom;
            rp = &r;
        }
        h.render_sdf_panel(x, y, w, h_px, radius, border_width, fill_rgba, border_rgba, glow_rgba, rp);
    };
    cb.push_layer = [h](const RectPx *scissor) -> uint32_t {
        if (!h.push_layer) return 0u;
        rml_bridge_rect_t r{};
        const rml_bridge_rect_t *rp = nullptr;
        if (scissor) {
            r.left = scissor->left; r.top = scissor->top;
            r.right = scissor->right; r.bottom = scissor->bottom;
            rp = &r;
        }
        return h.push_layer(rp);
    };
    cb.composite_layer = [h](uint32_t src_layer, uint32_t dst_layer,
                             bool replace_blend, float opacity, const RectPx *scissor) {
        if (!h.composite_layer) return;
        rml_bridge_rect_t r{};
        const rml_bridge_rect_t *rp = nullptr;
        if (scissor) {
            r.left = scissor->left; r.top = scissor->top;
            r.right = scissor->right; r.bottom = scissor->bottom;
            rp = &r;
        }
        h.composite_layer(src_layer, dst_layer, replace_blend, opacity, rp);
    };
    cb.pop_layer = [h]() {
        if (h.pop_layer) h.pop_layer();
    };
    cb.queue_async_work = [h](void (*fn)(void *ctx), void *ctx) -> bool {
        return h.queue_async_work ? h.queue_async_work(fn, ctx) : false;
    };
    cb.get_game_logo_size = [h](int &out_w, int &out_h) -> bool {
        out_w = 0; out_h = 0;
        return h.get_game_logo_size ? h.get_game_logo_size(&out_w, &out_h) : false;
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
    cb.fetch_episodes = [h]() -> std::vector<EpisodeItem> {
        std::vector<EpisodeItem> out;
        if (h.enum_episodes) {
            h.enum_episodes([](const char *id, const char *name,
                               const char *command, bool needs_skill, void *ctx) {
                auto *vec = static_cast<std::vector<EpisodeItem> *>(ctx);
                if (name && *name && command && *command) {
                    EpisodeItem ep;
                    ep.id = id ? id : "";
                    ep.name = name;
                    ep.command = command;
                    ep.needs_skill = needs_skill;
                    vec->push_back(std::move(ep));
                }
            }, &out);
        }
        return out;
    };
    cb.get_demo_status = [h]() -> DemoStatus {
        DemoStatus st{};
        if (h.get_demo_status) {
            h.get_demo_status(&st.recording, &st.playing, &st.paused);
        }
        return st;
    };
    cb.get_key_bindings = [h](const std::string &cmd, std::string &primary, std::string &secondary) {
        primary.clear();
        secondary.clear();
        if (!h.get_key_bindings || cmd.empty()) return;
        char p[64] = { 0 };
        char s[64] = { 0 };
        h.get_key_bindings(cmd.c_str(), p, sizeof(p), s, sizeof(s));
        primary = p;
        secondary = s;
    };
    cb.bind_key_num = [h](int engine_key, const std::string &cmd) {
        if (h.bind_key_num && !cmd.empty()) h.bind_key_num(engine_key, cmd.c_str());
    };
    cb.unbind_cmd = [h](const std::string &cmd) {
        if (h.unbind_cmd && !cmd.empty()) h.unbind_cmd(cmd.c_str());
    };
    cb.keynum_to_name = [h](int engine_key) -> std::string {
        const char *n = h.keynum_to_name ? h.keynum_to_name(engine_key) : nullptr;
        return n ? std::string(n) : std::string();
    };
    cb.get_key_binding_cmd = [h](int engine_key) -> std::string {
        const char *c = h.get_key_binding_cmd ? h.get_key_binding_cmd(engine_key) : nullptr;
        return c ? std::string(c) : std::string();
    };
    cb.reset_default_binds = [h]() {
        if (h.reset_default_binds) h.reset_default_binds();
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
    cb.fetch_hrtf_profiles = [h]() -> std::vector<std::string> {
        std::vector<std::string> out;
        if (h.enum_hrtf_profiles) {
            h.enum_hrtf_profiles([](int, const char *name, void *ctx) {
                auto *vec = static_cast<std::vector<std::string> *>(ctx);
                if (name && *name) vec->emplace_back(name);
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
        out.left_trigger = raw.left_trigger;
        out.right_trigger = raw.right_trigger;
        out.deadzone_left = raw.deadzone_left;
        out.deadzone_right = raw.deadzone_right;
        out.outer_deadzone = raw.outer_deadzone;
        out.buttons_mask = raw.buttons_mask;
        for (int i = 0; i < 16; i++)
            out.gyro_trace[i] = raw.gyro_trace[i];
        out.handover_count = raw.handover_count;
        out.twin_echoes_ignored = raw.twin_echoes_ignored;
        out.low_battery_warning = raw.low_battery_warning;
        out.rumble_low = raw.rumble_low;
        out.rumble_high = raw.rumble_high;
        out.rumble_lt = raw.rumble_lt;
        out.rumble_rt = raw.rumble_rt;
        out.rumble_dampen = raw.rumble_dampen;
        return true;
    };
    cb.fetch_storage_info = [h](std::string &out_mode, std::string &out_cache_summary) -> std::vector<StorageRowView> {
        std::vector<StorageRowView> rows;
        if (!h.get_storage_info) return rows;
        char mode_buf[64] = { 0 };
        char cache_buf[96] = { 0 };
        h.get_storage_info(mode_buf, sizeof(mode_buf), cache_buf, sizeof(cache_buf),
            [](const rml_bridge_storage_row_t *r, void *ctx) {
                if (!r || !ctx) return;
                auto *vec = static_cast<std::vector<StorageRowView> *>(ctx);
                StorageRowView row;
                row.folder_index = r->folder_index;
                row.label = r->label;
                row.path = r->path;
                row.size_label = r->size_label;
                vec->push_back(std::move(row));
            }, &rows);
        out_mode = mode_buf;
        out_cache_summary = cache_buf;
        return rows;
    };
    cb.open_storage_folder = [h](int folder_index, std::string &out_status) -> bool {
        if (!h.open_storage_folder) return false;
        char buf[320] = { 0 };
        bool ok = h.open_storage_folder(folder_index, buf, sizeof(buf));
        out_status = buf;
        return ok;
    };
    cb.pick_storage_folder = [h](const std::string &cvar_name, std::string &out_status) -> bool {
        if (!h.pick_storage_folder) return false;
        char buf[320] = { 0 };
        bool ok = h.pick_storage_folder(cvar_name.c_str(), buf, sizeof(buf));
        out_status = buf;
        return ok;
    };
    cb.clean_storage_caches = [h](std::string &out_status) -> bool {
        if (!h.clean_storage_caches) return false;
        char buf[320] = { 0 };
        bool ok = h.clean_storage_caches(buf, sizeof(buf));
        out_status = buf;
        return ok;
    };
    cb.request_server_refresh = [h]() {
        if (h.request_server_refresh) h.request_server_refresh();
    };
    cb.has_screen_keyboard = [h]() -> bool {
        return h.has_screen_keyboard ? h.has_screen_keyboard() : false;
    };
    cb.get_last_input_device = [h]() -> int {
        return h.get_last_input_device ? h.get_last_input_device() : 0;
    };
    cb.con_get_state = [h](ConsoleStateSnapshot &out) -> bool {
        if (!h.con_get_state) return false;
        rml_bridge_console_state_t raw{};
        h.con_get_state(&raw);
        out.text = raw.text ? raw.text : "";
        out.cursor_pos = raw.cursor_pos;
        out.sel_start = raw.sel_start;
        out.sel_end = raw.sel_end;
        out.overstrike = raw.overstrike;
        out.remote_mode = raw.remote_mode;
        out.open = raw.open;
        out.current_height = raw.current_height;
        out.dest_height = raw.dest_height;
        out.smooth_display = raw.smooth_display;
        out.display_line = raw.display_line;
        out.total_lines = raw.total_lines;
        out.log_generation = raw.log_generation;
        out.has_download = raw.has_download;
        out.download_percent = raw.download_percent;
        out.status_line = raw.status_line;
        out.clock_str = raw.clock_str;
        out.version_str = raw.version_str;
        out.show_version = raw.show_version;
        out.no_print = raw.no_print;
        out.completion_popup = raw.completion_popup;
        out.command_prefix = raw.command_prefix;
        out.private_start = raw.private_start;
        out.scroll_smooth = raw.scroll_smooth;
        out.scroll_smooth_speed = raw.scroll_smooth_speed;
        out.scroll_lines = raw.scroll_lines;
        out.alpha = raw.alpha;
        return true;
    };
    cb.con_get_raw_line_count = [h]() -> int {
        return h.con_get_raw_line_count ? h.con_get_raw_line_count() : 0;
    };
    cb.con_get_raw_line = [h](int idx, ConsoleRawLine &out) -> bool {
        if (!h.con_get_raw_line) return false;
        rml_bridge_console_line_t raw{};
        if (!h.con_get_raw_line(idx, &raw)) return false;
        out.text = raw.text ? raw.text : "";
        out.timestamp = raw.timestamp ? raw.timestamp : "";
        out.color = raw.color;
        out.seq = raw.seq;
        out.notify_alpha = raw.notify_alpha;
        return true;
    };
    cb.con_get_notify_lines = [h](int max_lines) -> std::vector<ConsoleRawLine> {
        std::vector<ConsoleRawLine> out;
        if (!h.con_get_notify_lines || max_lines <= 0) return out;
        rml_bridge_console_line_t stack_buf[8];
        std::vector<rml_bridge_console_line_t> heap_buf;
        rml_bridge_console_line_t *buf = stack_buf;
        if (max_lines > 8) {
            heap_buf.resize(static_cast<size_t>(max_lines));
            buf = heap_buf.data();
        }
        int n = h.con_get_notify_lines(buf, max_lines);
        out.reserve(static_cast<size_t>(n > 0 ? n : 0));
        for (int i = 0; i < n; ++i) {
            ConsoleRawLine rl;
            rl.text = buf[i].text ? buf[i].text : "";
            rl.timestamp = buf[i].timestamp ? buf[i].timestamp : "";
            rl.color = buf[i].color;
            rl.seq = buf[i].seq;
            rl.notify_alpha = buf[i].notify_alpha;
            out.push_back(std::move(rl));
        }
        return out;
    };
    cb.con_fill_notify_lines = [h](int max_lines, std::vector<ConsoleRawLine> &out) {
        if (!h.con_get_notify_lines || max_lines <= 0) {
            out.clear();
            return;
        }
        rml_bridge_console_line_t stack_buf[8];
        std::vector<rml_bridge_console_line_t> heap_buf;
        rml_bridge_console_line_t *buf = stack_buf;
        if (max_lines > 8) {
            heap_buf.resize(static_cast<size_t>(max_lines));
            buf = heap_buf.data();
        }
        int n = h.con_get_notify_lines(buf, max_lines);
        if (n <= 0) {
            out.clear();
            return;
        }
        out.resize(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            ConsoleRawLine &rl = out[static_cast<size_t>(i)];
            if (buf[i].text) rl.text.assign(buf[i].text);
            else rl.text.clear();
            if (buf[i].timestamp) rl.timestamp.assign(buf[i].timestamp);
            else rl.timestamp.clear();
            rl.color = buf[i].color;
            rl.seq = buf[i].seq;
            rl.notify_alpha = buf[i].notify_alpha;
        }
    };
    cb.con_set_edit = [h](const std::string &text, int cursor_pos, int sel_anchor) {
        if (h.con_set_edit) h.con_set_edit(text.c_str(), cursor_pos, sel_anchor);
    };
    cb.con_set_caret = [h](int cursor_pos, int sel_anchor) {
        if (h.con_set_caret) h.con_set_caret(cursor_pos, sel_anchor);
        else if (h.con_set_edit) h.con_set_edit(nullptr, cursor_pos, sel_anchor);
    };
    cb.con_submit = [h]() { if (h.con_submit) h.con_submit(); };
    cb.con_close = [h]() { if (h.con_close) h.con_close(); };
    cb.con_history_step = [h](int dir) { if (h.con_history_step) h.con_history_step(dir); };
    cb.con_scroll_by = [h](int d) { if (h.con_scroll_by) h.con_scroll_by(d); };
    cb.con_scroll_to_frac = [h](float f, int vis) { if (h.con_scroll_to_frac) h.con_scroll_to_frac(f, vis); };
    cb.con_scroll_to_edge = [h](bool bot) { if (h.con_scroll_to_edge) h.con_scroll_to_edge(bot); };
    cb.con_clear_log = [h]() { if (h.con_clear_log) h.con_clear_log(); };
    cb.con_insert_text = [h](const std::string &t) { if (h.con_insert_text) h.con_insert_text(t.c_str()); };
    cb.con_paste = [h]() { if (h.con_paste) h.con_paste(); };
    cb.con_enum_commands = [h]() -> std::vector<std::string> {
        std::vector<std::string> out;
        if (h.con_enum_commands) {
            h.con_enum_commands([](const char *name, void *ctx) {
                if (name && *name) static_cast<std::vector<std::string> *>(ctx)->emplace_back(name);
            }, &out);
        }
        return out;
    };
    cb.con_enum_cvars = [h]() -> std::vector<ConsoleCvarEntry> {
        std::vector<ConsoleCvarEntry> out;
        if (h.con_enum_cvars) {
            h.con_enum_cvars([](const rml_bridge_cvar_info_t *info, void *ctx) {
                if (!info || !info->name || !info->name[0]) return;
                ConsoleCvarEntry e;
                e.name = info->name;
                e.value = info->value ? info->value : "";
                e.default_value = info->default_value ? info->default_value : "";
                e.flags = info->flags;
                e.modified = info->modified;
                e.is_private = info->is_private;
                e.default_generator = info->default_generator;
                static_cast<std::vector<ConsoleCvarEntry> *>(ctx)->push_back(std::move(e));
            }, &out);
        }
        return out;
    };
    cb.con_find_cvar = [h](const std::string &name, ConsoleCvarEntry &out) -> bool {
        if (!h.con_find_cvar || name.empty()) return false;
        rml_bridge_cvar_info_t info{};
        if (!h.con_find_cvar(name.c_str(), &info)) return false;
        out.name = info.name ? info.name : name;
        out.value = info.value ? info.value : "";
        out.default_value = info.default_value ? info.default_value : "";
        out.flags = info.flags;
        out.modified = info.modified;
        out.is_private = info.is_private;
        out.default_generator = info.default_generator;
        return true;
    };
    cb.con_enum_aliases = [h]() -> std::vector<std::string> {
        std::vector<std::string> out;
        if (h.con_enum_aliases) {
            h.con_enum_aliases([](const char *name, void *ctx) {
                if (name && *name) static_cast<std::vector<std::string> *>(ctx)->emplace_back(name);
            }, &out);
        }
        return out;
    };
    cb.con_enum_arg_completions = [h](const std::string &cmd_line, int cursor_offset, bool &strip_quotes) -> std::vector<std::string> {
        std::vector<std::string> out;
        if (h.con_enum_arg_completions) {
            h.con_enum_arg_completions(cmd_line.c_str(), cursor_offset, &strip_quotes, [](const char *match, void *ctx) {
                if (match && *match) static_cast<std::vector<std::string> *>(ctx)->emplace_back(match);
            }, &out);
        }
        return out;
    };

    cb.online_get_snapshot = [h](OnlineSnapshot &out) -> bool {
        if (!h.online_get_snapshot) return false;
        rml_bridge_online_snapshot_t raw{};
        if (!h.online_get_snapshot(&raw)) return false;
        out.profile_supports = raw.profile_supports;
        out.platform_loaded = raw.platform_loaded;
        out.platform_logged_on = raw.platform_logged_on;
        out.overlay_active = raw.overlay_active;
        out.platform_caps = raw.platform_caps;
        out.account_id = raw.account_id;
        out.persona_name = raw.persona_name;
        out.platform_social_id = raw.platform_social_id;
        out.platform_provider = raw.platform_provider;
        out.service_loaded = raw.service_loaded;
        out.signed_in = raw.signed_in;
        out.crossplay_enabled = raw.crossplay_enabled;
        out.in_lobby = raw.in_lobby;
        out.is_lobby_host = raw.is_lobby_host;
        out.voice_transmitting = raw.voice_transmitting;
        out.service_caps = raw.service_caps;
        out.display_name = raw.display_name;
        out.platform_tag = raw.platform_tag;
        out.social_id = raw.social_id;
        out.service_provider = raw.service_provider;
        out.active_lobby_id = raw.active_lobby_id;
        out.active_room_code = raw.active_room_code;
        out.active_server_name = raw.active_server_name;
        out.active_map = raw.active_map;
        out.active_gametype = raw.active_gametype;
        out.active_players = raw.active_players;
        out.active_max_players = raw.active_max_players;
        out.active_access = raw.active_access;
        return true;
    };
    cb.online_sign_in = [h]() -> bool { return h.online_sign_in ? h.online_sign_in() : false; };
    cb.online_sign_out = [h]() { if (h.online_sign_out) h.online_sign_out(); };
    cb.online_search_lobbies = [h](bool xp, bool hf, const std::string &txt) -> bool {
        return h.online_search_lobbies ? h.online_search_lobbies(xp, hf, txt.c_str()) : false;
    };
    cb.online_fetch_lobbies = [h]() -> std::vector<OnlineLobbyItem> {
        std::vector<OnlineLobbyItem> out;
        if (h.online_enum_lobbies) {
            h.online_enum_lobbies([](const rml_bridge_online_lobby_t *raw, void *ctx) {
                if (!raw) return;
                OnlineLobbyItem it;
                it.lobby_id = raw->lobby_id;
                it.room_code = raw->room_code;
                it.server_name = raw->server_name;
                it.host_name = raw->host_name;
                it.map_name = raw->map_name;
                it.gametype = raw->gametype;
                it.mod_dir = raw->mod_dir;
                it.current_players = raw->current_players;
                it.max_players = raw->max_players;
                it.crossplay = raw->crossplay;
                it.joinable = raw->joinable;
                it.has_password = raw->has_password;
                static_cast<std::vector<OnlineLobbyItem> *>(ctx)->push_back(std::move(it));
            }, &out);
        }
        return out;
    };
    cb.online_create_lobby = [h](int access, int max_players, bool allow_crossplay,
                                 const std::string &server_name, const std::string &map_name,
                                 const std::string &gametype) -> bool {
        return h.online_create_lobby
            ? h.online_create_lobby(access, max_players, allow_crossplay,
                                    server_name.c_str(), map_name.c_str(), gametype.c_str())
            : false;
    };
    cb.online_join_lobby_id = [h](const std::string &id) -> bool {
        return h.online_join_lobby_id ? h.online_join_lobby_id(id.c_str()) : false;
    };
    cb.online_join_lobby_code = [h](const std::string &code) -> bool {
        return h.online_join_lobby_code ? h.online_join_lobby_code(code.c_str()) : false;
    };
    cb.online_leave_lobby = [h]() -> bool {
        return h.online_leave_lobby ? h.online_leave_lobby() : false;
    };
    cb.online_fetch_lobby_members = [h]() -> std::vector<OnlineMemberItem> {
        std::vector<OnlineMemberItem> out;
        if (h.online_enum_lobby_members) {
            h.online_enum_lobby_members([](const rml_bridge_online_member_t *raw, void *ctx) {
                if (!raw) return;
                OnlineMemberItem it;
                it.peer_id = raw->peer_id;
                it.display_name = raw->display_name;
                it.platform_tag = raw->platform_tag;
                it.social_id = raw->social_id;
                it.is_host = raw->is_host;
                it.is_local = raw->is_local;
                it.is_muted = raw->is_muted;
                it.is_speaking = raw->is_speaking;
                static_cast<std::vector<OnlineMemberItem> *>(ctx)->push_back(std::move(it));
            }, &out);
        }
        return out;
    };
    cb.online_kick_member = [h](uint64_t peer_id) -> bool {
        return h.online_kick_member ? h.online_kick_member(peer_id) : false;
    };
    cb.online_send_chat = [h](const std::string &msg, bool is_team) -> bool {
        return h.online_send_chat ? h.online_send_chat(msg.c_str(), is_team) : false;
    };
    cb.online_set_voice_tx = [h](bool tx) -> bool {
        return h.online_set_voice_tx ? h.online_set_voice_tx(tx) : false;
    };
    cb.online_set_peer_muted = [h](uint64_t peer_id, bool muted) -> bool {
        return h.online_set_peer_muted ? h.online_set_peer_muted(peer_id, muted) : false;
    };
    cb.online_fetch_friends = [h]() -> std::vector<OnlineFriendItem> {
        std::vector<OnlineFriendItem> out;
        if (h.online_enum_friends) {
            h.online_enum_friends([](const rml_bridge_online_friend_t *raw, void *ctx) {
                if (!raw) return;
                OnlineFriendItem it;
                it.account_id = raw->account_id;
                it.persona_name = raw->persona_name;
                it.presence = raw->presence;
                it.connect_string = raw->connect_string;
                it.persona_state = raw->persona_state;
                it.in_same_game = raw->in_same_game;
                static_cast<std::vector<OnlineFriendItem> *>(ctx)->push_back(std::move(it));
            }, &out);
        }
        return out;
    };
    cb.online_invite_friend = [h](uint64_t account_id) -> bool {
        return h.online_invite_friend ? h.online_invite_friend(account_id) : false;
    };
    cb.online_open_overlay = [h](const std::string &dialog, uint64_t subject_id) -> bool {
        return h.online_open_overlay ? h.online_open_overlay(dialog.c_str(), subject_id) : false;
    };
    cb.online_query_addons = [h]() -> bool {
        return h.online_query_addons ? h.online_query_addons() : false;
    };
    cb.online_fetch_addons = [h]() -> std::vector<OnlineAddonItem> {
        std::vector<OnlineAddonItem> out;
        if (h.online_enum_addons) {
            h.online_enum_addons([](const rml_bridge_online_addon_t *raw, void *ctx) {
                if (!raw) return;
                OnlineAddonItem it;
                it.addon_id = raw->addon_id;
                it.size_bytes = raw->size_bytes;
                it.installed = raw->installed;
                it.slug = raw->slug;
                it.title = raw->title;
                it.version = raw->version;
                static_cast<std::vector<OnlineAddonItem> *>(ctx)->push_back(std::move(it));
            }, &out);
        }
        return out;
    };
    cb.online_download_addon = [h](uint64_t addon_id) -> bool {
        return h.online_download_addon ? h.online_download_addon(addon_id) : false;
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

void RmlBridge_SetMultiplayerTab(void *handle, int tab)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->SetMultiplayerTab(tab);
    }
}

void RmlBridge_SetModsTab(void *handle, int tab)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->SetModsTab(tab);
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
    snap.slot_count = (hud->slot_count > 5) ? 5 : ((hud->slot_count < 0) ? 0 : hud->slot_count);
    for (int i = 0; i < snap.slot_count; ++i) {
        snap.slot_labels[i] = hud->slot_labels[i] ? hud->slot_labels[i] : "";
        snap.slot_values[i] = hud->slot_values[i];
    }
    snap.fps = hud->fps;
    snap.ping_ms = hud->ping_ms;
    snap.speed_ups = hud->speed_ups;
    snap.clock_label = hud->clock_label ? hud->clock_label : "";
    snap.map_label = hud->map_label ? hud->map_label : "";
    snap.now_playing = hud->now_playing ? hud->now_playing : "";
    snap.subtitle_line = hud->subtitle_line ? hud->subtitle_line : "";
    snap.subtitle_lines.clear();
    int sc = hud->subtitle_count;
    if (sc > 4) sc = 4;
    for (int i = 0; i < sc; ++i) {
        if (hud->subtitle_lines[i] && hud->subtitle_lines[i][0])
            snap.subtitle_lines.emplace_back(hud->subtitle_lines[i]);
    }
    if (snap.subtitle_lines.empty() && !snap.subtitle_line.empty()) {
        snap.subtitle_lines.push_back(snap.subtitle_line);
    }
    snap.show_hud = hud->show_hud;

    snap.slot_rich_count = (hud->slot_rich_count > RML_HUD_MAX_SLOTS) ? RML_HUD_MAX_SLOTS
                         : ((hud->slot_rich_count < 0) ? 0 : hud->slot_rich_count);
    for (int i = 0; i < snap.slot_rich_count; ++i) {
        snap.slots[i].label      = hud->slots[i].label ? hud->slots[i].label : "";
        snap.slots[i].value_text = hud->slots[i].value_text ? hud->slots[i].value_text : "";
        snap.slots[i].sub_text   = hud->slots[i].sub_text ? hud->slots[i].sub_text : "";
        snap.slots[i].value_int  = hud->slots[i].value_int;
        snap.slots[i].bar_frac   = hud->slots[i].bar_frac;
        snap.slots[i].tone       = hud->slots[i].tone ? hud->slots[i].tone : "";
    }
    snap.split_left_count = hud->split_left_count > 0 ? hud->split_left_count : 2;

    snap.stealth_label = hud->stealth_label ? hud->stealth_label : "";
    snap.stealth_frac  = hud->stealth_frac;
    for (int i = 0; i < RML_HUD_MAX_SIDEKICKS; ++i) {
        snap.sidekick_lines[i] = hud->sidekick_lines[i] ? hud->sidekick_lines[i] : "";
    }

    snap.banner_line1      = hud->banner_line1 ? hud->banner_line1 : "";
    snap.banner_line2      = hud->banner_line2 ? hud->banner_line2 : "";
    snap.boss_name         = hud->boss_name ? hud->boss_name : "";
    snap.boss_frac         = hud->boss_frac;
    snap.boss_value_text   = hud->boss_value_text ? hud->boss_value_text : "";
    snap.centerprint_text  = hud->centerprint_text ? hud->centerprint_text : "";
    snap.centerprint_alpha = hud->centerprint_alpha;

    snap.telem_fps       = hud->telem_fps ? hud->telem_fps : "";
    snap.telem_speed     = hud->telem_speed ? hud->telem_speed : "";
    snap.telem_timer     = hud->telem_timer ? hud->telem_timer : "";
    snap.telem_kills     = hud->telem_kills ? hud->telem_kills : "";
    snap.telem_net       = hud->telem_net ? hud->telem_net : "";
    snap.telem_net_tone  = hud->telem_net_tone ? hud->telem_net_tone : "";
    snap.top_right_extra = hud->top_right_extra ? hud->top_right_extra : "";

    snap.badge_count = (hud->badge_count > RML_HUD_MAX_BADGES) ? RML_HUD_MAX_BADGES
                     : ((hud->badge_count < 0) ? 0 : hud->badge_count);
    for (int i = 0; i < snap.badge_count; ++i) {
        snap.badges[i].text = hud->badges[i].text ? hud->badges[i].text : "";
        snap.badges[i].tone = hud->badges[i].tone ? hud->badges[i].tone : "";
    }

    snap.weapon_line = hud->weapon_line ? hud->weapon_line : "";

    snap.party_count = (hud->party_count > RML_HUD_MAX_PARTY) ? RML_HUD_MAX_PARTY
                     : ((hud->party_count < 0) ? 0 : hud->party_count);
    for (int i = 0; i < snap.party_count; ++i) {
        snap.party[i].name      = hud->party[i].name ? hud->party[i].name : "";
        snap.party[i].level     = hud->party[i].level;
        snap.party[i].hp        = hud->party[i].hp;
        snap.party[i].max_hp    = hud->party[i].max_hp;
        snap.party[i].nrg       = hud->party[i].nrg;
        snap.party[i].max_nrg   = hud->party[i].max_nrg;
        snap.party[i].is_leader = hud->party[i].is_leader;
    }
    snap.interact_prompt  = hud->interact_prompt ? hud->interact_prompt : "";
    snap.dialogue_speaker = hud->dialogue_speaker ? hud->dialogue_speaker : "";
    snap.dialogue_line1   = hud->dialogue_line1 ? hud->dialogue_line1 : "";
    snap.dialogue_line2   = hud->dialogue_line2 ? hud->dialogue_line2 : "";

    snap.hide_vitals          = hud->hide_vitals;
    snap.chat_line_count = std::clamp(hud->chat_line_count, 0, kHudMaxChatLines);
    for (int i = 0; i < snap.chat_line_count; ++i) {
        if (hud->chat_lines[i].timestamp) snap.chat_lines[i].timestamp = hud->chat_lines[i].timestamp;
        if (hud->chat_lines[i].text)      snap.chat_lines[i].text      = hud->chat_lines[i].text;
        snap.chat_lines[i].kind  = hud->chat_lines[i].kind;
        snap.chat_lines[i].alpha = hud->chat_lines[i].alpha;
    }
    snap.chat_scroll          = hud->chat_scroll;
    snap.chat_max_scroll      = hud->chat_max_scroll;
    snap.chat_total           = hud->chat_total;
    snap.chat_input_open      = hud->chat_input_open;
    snap.chat_input_team      = hud->chat_input_team;
    if (hud->chat_input_text) snap.chat_input_text = hud->chat_input_text;
    snap.chat_input_cursor    = hud->chat_input_cursor;
    snap.chat_show_timestamps = hud->chat_show_timestamps;
    snap.chat_width_mode      = hud->chat_width_mode;
    snap.chat_bg_mode         = hud->chat_bg_mode;
    snap.hud_owns_chat        = hud->hud_owns_chat;
    snap.hud_owns_notify      = hud->hud_owns_notify;

    snap.demo_bar_h_px        = hud->demo_bar_h_px;
    snap.weapon_bar_right_px  = hud->weapon_bar_right_px;
    snap.weapon_bar_bottom_px = hud->weapon_bar_bottom_px;
    snap.hud_alpha            = hud->hud_alpha;
    snap.safe_zone_frac       = hud->safe_zone_frac;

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

    if (rt->IsKeyBindCapturing()) {
        return rt->OnKeyBindCapture(engine_key, down);
    }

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

void RmlBridge_AddOrUpdateServerEx(void *handle, const char *name, const char *mod,
                                   const char *map, const char *players, const char *address,
                                   int num_players, int max_players, int ping,
                                   int needpass, int anticheat, bool profile_compat,
                                   const char *ruleset, const char *roster,
                                   const char *rules_summary)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    if (!rt) return;
    ServerItem item;
    item.name = name ? name : "";
    item.mod = mod ? mod : "";
    item.map = map ? map : "";
    item.players = players ? players : "";
    item.address = address ? address : "";
    item.num_players = num_players;
    item.max_players = max_players;
    item.ping = ping;
    item.needpass = needpass;
    item.anticheat = anticheat;
    item.profile_compat = profile_compat;
    item.ruleset = ruleset ? ruleset : "";
    item.roster = roster ? roster : "";
    item.rules_summary = rules_summary ? rules_summary : "";
    rt->AddOrUpdateServer(item);
}

void RmlBridge_AddOrUpdateServer(void *handle, const char *name, const char *map,
                                 const char *players, const char *address,
                                 int num_players, int max_players, int ping)
{
    RmlBridge_AddOrUpdateServerEx(handle, name, "baseq2", map, players, address,
                                  num_players, max_players, ping,
                                  0, 0, true, "", "", "");
}

void RmlBridge_SyncFromCvars(void *handle)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->SyncFromCvars();
    }
}

void RmlBridge_RefreshDisplays(void *handle)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->RefreshDisplays();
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

bool RmlBridge_RenderConsole(void *handle)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    return rt ? rt->RenderConsole() : false;
}

bool RmlBridge_IsConsoleActive(void *handle)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    return rt ? rt->IsConsoleActive() : false;
}

void RmlBridge_ConsoleOnOpenStateChanged(void *handle, bool open)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->OnConsoleOpenStateChanged(open);
    }
}

bool RmlBridge_ConsoleKeyEvent(void *handle, int engine_key, bool shift, bool ctrl, bool alt, bool down)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    if (!rt) return false;

    if (engine_key == EK_MOUSE1) return rt->OnConsoleMouseButton(0, down);
    if (engine_key == EK_MOUSE2) return rt->OnConsoleMouseButton(1, down);
    if (engine_key == EK_MOUSE3) return rt->OnConsoleMouseButton(2, down);
    if (engine_key == EK_MWHEELUP) return down ? rt->OnConsoleMouseWheel(-1.0f) : true;
    if (engine_key == EK_MWHEELDOWN) return down ? rt->OnConsoleMouseWheel(1.0f) : true;

    int mods = 0;
    if (shift) mods |= Rml::Input::KM_SHIFT;
    if (ctrl) mods |= Rml::Input::KM_CTRL;
    if (alt) mods |= Rml::Input::KM_ALT;

    GamepadButton pad_btn = TranslateGamepadButton(engine_key);
    bool is_gp = false;
    int rml_key = TranslateEngineKey(engine_key, is_gp);
    return rt->OnConsoleKeyEvent(rml_key, mods, down, pad_btn);
}

void RmlBridge_ConsoleCharEvent(void *handle, uint32_t codepoint)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->OnConsoleCharEvent(codepoint);
    }
}

void RmlBridge_ConsoleMouseMove(void *handle, int x, int y)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->OnConsoleMouseMove(x, y);
    }
}

void RmlBridge_ConsoleMouseLeave(void *handle)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->OnConsoleMouseLeave();
    }
}

bool RmlBridge_ConsoleHandleEscape(void *handle)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    return rt ? rt->OnConsoleEscape() : false;
}

void RmlBridge_ConsolePointerTest(void *handle, int x, int y, bool has_drag, int end_x, int end_y)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->ConsolePointerTest(x, y, has_drag, end_x, end_y);
    }
}

size_t RmlBridge_FormatConsoleReport(void *handle, char *buf, size_t buf_size)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    if (!rt || !buf || buf_size == 0) return 0;
    std::string rpt = rt->FormatConsoleReport();
    int n = std::snprintf(buf, buf_size, "%s", rpt.c_str());
    return n > 0 ? static_cast<size_t>(n) : 0;
}

void RmlBridge_RenderOsk(void *handle)
{
    if (auto *rt = static_cast<RmlRuntime *>(handle)) {
        rt->RenderOsk();
    }
}

bool RmlBridge_RenderPointer(void *handle, bool in_window)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    return rt && rt->RenderPointer(in_window);
}

bool RmlBridge_IsOskActive(void *handle)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    return rt ? rt->IsOskActive() : false;
}

bool RmlBridge_IsOskServingConsole(void *handle)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    return rt ? rt->IsOskServingConsole() : false;
}

bool RmlBridge_OskKeyEvent(void *handle, int engine_key, bool shift, bool ctrl, bool alt, bool down)
{
    (void)shift; (void)ctrl; (void)alt;
    auto *rt = static_cast<RmlRuntime *>(handle);
    if (!rt || !rt->IsOskActive()) return false;

    GamepadButton pad_btn = TranslateGamepadButton(engine_key);
    if (pad_btn != GamepadButton::None) {
        return rt->OnOskGamepadKey(pad_btn, down);
    }
    if (engine_key == EK_MOUSE1 || engine_key == EK_MOUSE2 || engine_key == EK_MOUSE3) {
        if (!rt->IsPointerOverOsk()) return false;
        int btn = (engine_key == EK_MOUSE1) ? 0 : ((engine_key == EK_MOUSE2) ? 1 : 2);
        return rt->OnOskMouseButton(btn, down);
    }
    if (engine_key == EK_MWHEELUP || engine_key == EK_MWHEELDOWN) {
        if (!rt->IsPointerOverOsk()) return false;
        return down ? rt->OnOskMouseWheel(engine_key == EK_MWHEELUP ? -1.0f : 1.0f) : true;
    }
    return false;
}

size_t RmlBridge_OskCommand(void *handle, const char *verb, int arg_index, char *buf, size_t buf_size)
{
    auto *rt = static_cast<RmlRuntime *>(handle);
    if (!rt) return 0;
    std::string out = rt->ExecOskCommand(verb ? verb : "", arg_index);
    if (buf && buf_size > 0) {
        int n = std::snprintf(buf, buf_size, "%s", out.c_str());
        return n > 0 ? static_cast<size_t>(n) : 0;
    }
    return out.size();
}

} // extern "C"
