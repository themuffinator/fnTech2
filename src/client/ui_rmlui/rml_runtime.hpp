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

#pragma once

#include "client/presets.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fntech2::ui {

struct Vertex2D {
    float pos[2];
    float uv[2];
    uint32_t rgba;
};

struct RectPx {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

struct PerfStats {
    double cpu_update_ms = 0.0;
    double cpu_render_ms = 0.0;
    double last_page_open_ms = 0.0;
    uint32_t layout_passes = 0;
    uint32_t geometry_compiles = 0;
    uint32_t raw_draw_calls = 0;
    uint32_t coalesced_draw_calls = 0;
    uint32_t vertices = 0;
    uint32_t texture_uploads = 0;
    uint32_t active_geometries = 0;
    uint32_t active_textures = 0;
    uint32_t prefetched_screens = 0;
};

struct MapItem {
    std::string title;
    std::string bsp;
};

struct ServerItem {
    std::string name;
    std::string map;
    std::string players;
    std::string address;
    int num_players = 0;
    int max_players = 0;
    int ping = 0;
};

struct SaveItem {
    std::string slot;
    std::string comment;
};

struct DemoItem {
    std::string name;
    std::string ext;
};

struct ModItem {
    std::string title;
    std::string dir;
};

struct SettingRowView {
    std::string key;
    std::string label;
    std::string desc;
    std::string value_label;
    bool enabled = true;
    bool modified = false;
};

struct HudSnapshot {
    int health = 100;
    int armor = 0;
    int ammo = 0;
    int fps = 60;
    std::string map_label;
    std::string now_playing;
    bool show_hud = false;
};

struct HostCallbacks {
    std::function<double()> get_time_sec;
    std::function<void(int level, const char *msg)> log;
    std::function<std::string(const char *cvar)> get_cvar;
    std::function<void(const char *cvar, const char *val)> set_cvar;
    std::function<void(const char *cmd)> exec_cmd;
    std::function<std::string()> get_profile_key;
    std::function<std::string()> get_profile_title;
    std::function<std::string()> get_renderer_name;
    std::function<std::string()> get_version_string;
    std::function<std::string()> get_active_game_dir;
    std::function<bool()> is_in_game;
    std::function<bool()> vulkan_compiled;
    std::function<std::string()> get_clipboard;
    std::function<void(const std::string &)> set_clipboard;
    std::function<bool(const std::string &vpath, std::string &out)> load_vfs_file;
    std::function<void()> on_close_menu;
    std::function<void()> on_switch_classic;
    std::function<void(const std::string &sound)> play_sound;

    /* Rendering bridge (can be headless/counting doubles in tests/benchmarks) */
    std::function<uint32_t(const Vertex2D *verts, uint32_t nverts,
                           const uint32_t *indices, uint32_t nindices)> compile_geometry;
    std::function<void(uint32_t geom, float tx, float ty, const float *transform_4x4,
                       uint32_t texture, bool premul, const RectPx *scissor)> render_geometry;
    std::function<void(uint32_t geom)> release_geometry;
    std::function<uint32_t(const uint8_t *rgba, int w, int h)> create_texture;
    std::function<uint32_t(const std::string &source, int &out_w, int &out_h)> load_texture;
    std::function<void(uint32_t tex)> release_texture;

    /* Data providers */
    std::function<std::vector<MapItem>()> fetch_maps;
    std::function<std::vector<SaveItem>()> fetch_saves;
    std::function<std::vector<DemoItem>()> fetch_demos;
    std::function<std::vector<ModItem>()> fetch_mods;
    std::function<std::vector<std::string>()> fetch_player_models;
    std::function<std::vector<std::string>(const std::string &model)> fetch_player_skins;
    std::function<std::vector<std::string>()> fetch_audio_devices;
    std::function<std::string(bool &out_paused)> get_now_playing;
    std::function<void()> request_server_refresh;
};

bool IsSafeVirtualPath(const std::string &path);

class RmlRuntime {
public:
    explicit RmlRuntime(HostCallbacks host);
    ~RmlRuntime();

    RmlRuntime(const RmlRuntime &) = delete;
    RmlRuntime &operator=(const RmlRuntime &) = delete;

    bool Init(int width, int height, float dpi_scale);
    void Shutdown();
    bool IsInitialized() const;

    void Resize(int width, int height, float dpi_scale);
    bool OpenScreen(const std::string &screen_name);
    void CloseMenu();
    bool IsMenuOpen() const;
    bool IsOpaque() const;
    std::string ActiveScreen() const;

    /* Returns true if frame ran without error. Zero layout passes when idle. */
    void Tick(double now_sec);
    void RenderMenu();
    void RenderHud(const HudSnapshot &hud);

    /* Input routing (coordinates in physical pixels) */
    void OnMouseMove(int x, int y);
    void OnMouseButton(int button, bool down);
    void OnMouseWheel(float delta_y);
    bool OnKeyEvent(int rml_key, int modifiers, bool down, bool is_gamepad);
    void OnCharEvent(uint32_t codepoint);

    /* Server browser live updates */
    void ClearServers();
    void AddOrUpdateServer(const ServerItem &item);
    void SetMapsForTest(std::vector<MapItem> maps);
    void SetDemosForTest(std::vector<DemoItem> demos);
    void SetSettingsFilter(const std::string &filter);
    void SetSettingsTab(int tab);
    void ScrollList(const std::string &which, int delta);
    void MarkDirty();

    /* Telemetry & diagnostics */
    const PerfStats &Stats() const;
    std::string FormatPerfJson() const;
    bool ScreenHasFallback(const std::string &screen) const;
    bool WantsTextInput() const;
    void SyncFromCvars();
    bool IsPlayerPreviewActive() const;
    RectPx PlayerPreviewRectPx() const;
    std::string SelectedPlayerModel() const;
    std::string SelectedPlayerSkin() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fntech2::ui
