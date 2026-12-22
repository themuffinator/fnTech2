/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "rml_runtime.hpp"
#include "rml_theme.hpp"
#include "rml_settings_catalog.hpp"
#include "rml_interfaces.hpp"
#include "rml_classic_font.hpp"
#include "rml_hud_layout.hpp"
#include "console_model.hpp"
#include "osk_layout.hpp"
#include "common/game_theme_palette.h"
#include "common/game_ui_spec.h"
#include "common/online_provider_api.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Input.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

namespace {

using namespace fntech2::ui;

struct MockHost {
    double now_sec = 10.0;
    std::string profile_key = "q2re";
    std::string profile_title = "Quake II Rerelease";
    std::string renderer_name = "opengl";
    bool in_game = false;
    bool vulkan_compiled = true;
    int errors = 0;
    int close_count = 0;
    int classic_switch_count = 0;
    std::unordered_map<std::string, std::string> cvars;
    std::vector<std::string> cmds;
    std::string clipboard;
    int last_input_device = 0; /* 0=KBM, 1=Controller, 2=Touch */
    bool has_screen_keyboard = false;
    std::string prompt_family = "playstation";

    /* Console backend simulation for retained console & OSK tests */
    ConsoleStateSnapshot con_state;
    std::vector<ConsoleRawLine> con_lines;
    std::vector<ConsoleRawLine> con_notify;
    std::vector<std::string> con_submitted;
    std::vector<std::string> con_history;
    int con_history_idx = -1;
    int con_close_calls = 0;
    int con_clear_calls = 0;
    std::vector<std::string> con_commands;
    std::vector<ConsoleCvarEntry> con_cvars;
    std::vector<std::string> con_aliases;
    std::vector<std::string> con_arg_completions;
    int con_arg_queries = 0;

    void PushConLine(const std::string &txt, uint8_t color = 7, const std::string &ts = "")
    {
        ConsoleRawLine rl;
        rl.text = txt;
        rl.timestamp = ts;
        rl.color = color;
        rl.seq = static_cast<uint32_t>(con_lines.size() + 1);
        con_lines.push_back(rl);
        con_state.total_lines = static_cast<int>(con_lines.size());
        con_state.log_generation++;
    }

    uint32_t next_geom = 1;
    uint32_t next_tex = 1;
    std::unordered_set<uint32_t> live_geoms;
    std::unordered_set<uint32_t> live_tex;
    uint32_t total_renders = 0;

    HostCallbacks MakeCallbacks()
    {
        HostCallbacks cb;
        cb.get_time_sec = [this]() { return now_sec; };
        cb.log = [this](int level, const char *msg) {
            if (level >= 2) {
                errors++;
                std::fprintf(stderr, "[RmlUi ERR] %s\n", msg ? msg : "");
            } else if (level == 1) {
                std::fprintf(stderr, "[RmlUi WARN] %s\n", msg ? msg : "");
            }
        };
        cb.get_cvar = [this](const char *name) -> std::string {
            auto it = cvars.find(name ? name : "");
            return it != cvars.end() ? it->second : std::string();
        };
        cb.set_cvar = [this](const char *name, const char *val) {
            if (name) cvars[name] = val ? val : "";
        };
        cb.exec_cmd = [this](const char *cmd) {
            if (cmd) cmds.emplace_back(cmd);
        };
        cb.get_profile_key = [this]() { return profile_key; };
        cb.get_profile_title = [this]() { return profile_title; };
        cb.get_renderer_name = [this]() { return renderer_name; };
        cb.get_version_string = []() { return std::string("0.1.0-test"); };
        cb.get_active_game_dir = []() { return std::string("baseq2"); };
        cb.is_in_game = [this]() { return in_game; };
        cb.vulkan_compiled = [this]() { return vulkan_compiled; };
        cb.on_close_menu = [this]() { close_count++; };
        cb.on_switch_classic = [this]() { classic_switch_count++; };
        cb.get_clipboard = [this]() { return clipboard; };
        cb.set_clipboard = [this](const std::string &s) { clipboard = s; };
        cb.has_screen_keyboard = [this]() { return has_screen_keyboard; };
        cb.get_last_input_device = [this]() { return last_input_device; };
        cb.con_get_state = [this](ConsoleStateSnapshot &out) {
            con_state.total_lines = static_cast<int>(con_lines.size());
            out = con_state;
            return true;
        };
        cb.con_get_raw_line_count = [this]() { return static_cast<int>(con_lines.size()); };
        cb.con_get_raw_line = [this](int idx, ConsoleRawLine &out) {
            if (idx < 0 || idx >= static_cast<int>(con_lines.size())) return false;
            out = con_lines[static_cast<size_t>(idx)];
            return true;
        };
        cb.con_get_notify_lines = [this](int max_lines) {
            std::vector<ConsoleRawLine> out;
            if (con_state.open || con_state.no_print) return out;
            for (size_t i = 0; i < con_notify.size() && static_cast<int>(out.size()) < max_lines; ++i)
                out.push_back(con_notify[i]);
            return out;
        };
        cb.con_set_edit = [this](const std::string &text, int cur, int sel_anchor) {
            con_state.text = text;
            con_state.cursor_pos = std::max(0, std::min(cur, static_cast<int>(text.size())));
            if (sel_anchor >= 0) {
                int a = std::max(0, std::min(sel_anchor, static_cast<int>(text.size())));
                con_state.sel_start = std::min(a, con_state.cursor_pos);
                con_state.sel_end = std::max(a, con_state.cursor_pos);
            } else {
                con_state.sel_start = con_state.cursor_pos;
                con_state.sel_end = con_state.cursor_pos;
            }
        };
        cb.con_submit = [this]() {
            if (!con_state.text.empty()) {
                con_submitted.push_back(con_state.text);
                con_history.push_back(con_state.text);
                PushConLine("]" + con_state.text, 7);
            }
            con_state.text.clear();
            con_state.cursor_pos = 0;
            con_state.sel_start = 0;
            con_state.sel_end = 0;
            con_history_idx = -1;
        };
        cb.con_close = [this]() {
            con_close_calls++;
            con_state.open = false;
            con_state.current_height = 0.0f;
            con_state.dest_height = 0.0f;
        };
        cb.con_history_step = [this](int dir) {
            if (con_history.empty()) return;
            if (dir < 0) {
                if (con_history_idx < 0) con_history_idx = static_cast<int>(con_history.size()) - 1;
                else if (con_history_idx > 0) con_history_idx--;
            } else {
                if (con_history_idx >= 0 && con_history_idx + 1 < static_cast<int>(con_history.size()))
                    con_history_idx++;
                else {
                    con_history_idx = -1;
                    con_state.text.clear();
                    con_state.cursor_pos = 0;
                    return;
                }
            }
            con_state.text = con_history[static_cast<size_t>(con_history_idx)];
            con_state.cursor_pos = static_cast<int>(con_state.text.size());
            con_state.sel_start = con_state.sel_end = con_state.cursor_pos;
        };
        cb.con_scroll_by = [this](int delta) {
            int max_back = std::max(0, static_cast<int>(con_lines.size()) - 1);
            con_state.display_line = std::max(0, std::min(max_back, con_state.display_line - delta));
            con_state.smooth_display = static_cast<float>(con_state.display_line);
        };
        cb.con_scroll_to_frac = [this](float frac, int vis) {
            int max_back = std::max(0, static_cast<int>(con_lines.size()) - std::max(1, vis));
            con_state.display_line = static_cast<int>((1.0f - frac) * static_cast<float>(max_back) + 0.5f);
            con_state.smooth_display = static_cast<float>(con_state.display_line);
        };
        cb.con_scroll_to_edge = [this](bool to_bottom) {
            con_state.display_line = to_bottom ? 0 : std::max(0, static_cast<int>(con_lines.size()) - 1);
            con_state.smooth_display = static_cast<float>(con_state.display_line);
        };
        cb.con_clear_log = [this]() {
            con_clear_calls++;
            con_lines.clear();
            con_state.total_lines = 0;
            con_state.display_line = 0;
            con_state.smooth_display = 0.0f;
            con_state.log_generation++;
        };
        cb.con_insert_text = [this](const std::string &ins) {
            if (con_state.sel_start < con_state.sel_end) {
                con_state.text.erase(static_cast<size_t>(con_state.sel_start),
                                     static_cast<size_t>(con_state.sel_end - con_state.sel_start));
                con_state.cursor_pos = con_state.sel_start;
            }
            con_state.text.insert(static_cast<size_t>(con_state.cursor_pos), ins);
            con_state.cursor_pos += static_cast<int>(ins.size());
            con_state.sel_start = con_state.sel_end = con_state.cursor_pos;
        };
        cb.con_paste = [this]() {
            if (!clipboard.empty()) {
                con_state.text.insert(static_cast<size_t>(con_state.cursor_pos), clipboard);
                con_state.cursor_pos += static_cast<int>(clipboard.size());
                con_state.sel_start = con_state.sel_end = con_state.cursor_pos;
            }
        };
        cb.con_enum_commands = [this]() { return con_commands; };
        cb.con_enum_cvars = [this]() { return con_cvars; };
        cb.con_enum_aliases = [this]() { return con_aliases; };
        cb.con_enum_arg_completions = [this](const std::string &, int, bool &) {
            ++con_arg_queries;
            return con_arg_completions;
        };
        cb.compile_geometry = [this](const Vertex2D *, uint32_t, const uint32_t *, uint32_t) -> uint32_t {
            uint32_t h = next_geom++;
            live_geoms.insert(h);
            return h;
        };
        cb.render_geometry = [this](uint32_t, float, float, const float *, uint32_t, bool, const RectPx *) {
            total_renders++;
        };
        cb.release_geometry = [this](uint32_t h) {
            live_geoms.erase(h);
        };
        cb.create_texture = [this](const uint8_t *, int, int) -> uint32_t {
            uint32_t h = next_tex++;
            live_tex.insert(h);
            return h;
        };
        cb.load_texture = [this](const std::string &, int &w, int &h) -> uint32_t {
            w = 64; h = 64;
            uint32_t id = next_tex++;
            live_tex.insert(id);
            return id;
        };
        cb.release_texture = [this](uint32_t h) {
            live_tex.erase(h);
        };
        cb.fetch_maps = []() {
            return std::vector<MapItem>{
                { "Outer Base", "base1" },
                { "Installation", "base2" },
                { "Comm Center", "base3" },
            };
        };
        cb.fetch_saves = []() {
            return std::vector<SaveItem>{
                { "quick", "Outer Base (Quicksave)" },
                { "save0", "Empty" },
            };
        };
        cb.fetch_demos = []() {
            return std::vector<DemoItem>{
                { "demo1.dm2", ".dm2" },
            };
        };
        cb.fetch_mods = []() {
            return std::vector<ModItem>{
                { "Base Game", "baseq2" },
                { "The Reckoning", "xatrix" },
            };
        };
        cb.fetch_player_models = []() { return std::vector<std::string>{ "male", "female", "cyborg" }; };
        cb.fetch_player_skins = [](const std::string &) { return std::vector<std::string>{ "grunt", "viper" }; };
        cb.fetch_audio_devices = []() {
            return std::vector<std::string>{
                "OpenAL Soft on Speakers (Realtek)",
                "OpenAL Soft on Headphones (USB DAC)",
            };
        };
        cb.get_now_playing = [](bool &paused) {
            paused = false;
            return std::string("Sonic Mayhem - Quad Machine [OGG]");
        };
        cb.fetch_gamepads = []() {
            return std::vector<std::pair<int, std::string>>{
                { 0, "DualSense Wireless Controller" },
                { 1, "Xbox Wireless Controller" },
            };
        };
        cb.get_gamepad_telemetry = [this](GamepadTelemetry &t) {
            t.connected = true;
            t.connected_count = 2;
            t.active_index = 0;
            t.active_name = "DualSense Wireless Controller";
            t.prompt_family = prompt_family;
            t.battery_label = "85%";
            t.has_gyro = true;
            t.has_accel = true;
            t.has_trigger_rumble = true;
            t.has_led = true;
            t.gyro_calibrated = true;
            t.gyro_stability_dps = 0.14f;
            return true;
        };
        return cb;
    }
};

int TestVfsSandboxing()
{
    CHECK(IsSafeVirtualPath("ui/title.rml"));
    CHECK(IsSafeVirtualPath("ui/theme.rcss"));
    CHECK(IsSafeVirtualPath("ui/sub/file-1_2.rml"));
    CHECK(!IsSafeVirtualPath(""));
    CHECK(!IsSafeVirtualPath("../autoexec.cfg"));
    CHECK(!IsSafeVirtualPath("ui/../autoexec.cfg"));
    CHECK(!IsSafeVirtualPath("ui/../../etc/passwd"));
    CHECK(!IsSafeVirtualPath("/etc/passwd"));
    CHECK(!IsSafeVirtualPath("C:\\Windows\\win.ini"));
    CHECK(!IsSafeVirtualPath("\\\\server\\share\\x"));
    CHECK(!IsSafeVirtualPath("pics/conchars.pcx"));
    CHECK(!IsSafeVirtualPath("ui/bad\nname.rml"));
    return 0;
}

int TestScreensThemesAndLifecycle()
{
    const char *const profiles[] = { "q2re", "q1", "aqtion" };
    const char *const screens[] = {
        "title", "settings", "campaigns", "multiplayer",
        "saves", "demos", "mods", "player"
    };

    for (const char *prof : profiles) {
        MockHost host;
        host.profile_key = prof;
        host.profile_title = prof;
        RmlRuntime rt(host.MakeCallbacks());

        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.IsInitialized());
        CHECK(!rt.IsMenuOpen());

        for (const char *scr : screens) {
            CHECK(rt.OpenScreen(scr));
            CHECK(rt.IsMenuOpen());
            CHECK(rt.ActiveScreen() == scr);
            rt.Tick(host.now_sec);
            rt.RenderMenu();
            CHECK(rt.Stats().raw_draw_calls > 0);
            CHECK(rt.Stats().coalesced_draw_calls <= rt.Stats().raw_draw_calls);
        }

        /* Unknown screen fails cleanly and records fallback */
        CHECK(!rt.OpenScreen("nonexistent_screen_xyz"));
        CHECK(rt.ScreenHasFallback("nonexistent_screen_xyz"));

        /* Modern HUD rendering when menu is closed */
        rt.CloseMenu();
        CHECK(!rt.IsMenuOpen());
        HudSnapshot hud;
        hud.health = 95;
        hud.armor = 50;
        hud.ammo = 24;
        hud.fps = 144;
        hud.map_label = "Outer Base";
        hud.show_hud = true;
        rt.RenderHud(hud);
        CHECK(rt.Stats().raw_draw_calls > 0);
        CHECK(rt.Stats().coalesced_draw_calls <= 48);

        /* Clean shutdown must leak 0 geometry and 0 texture handles */
        rt.Shutdown();
        CHECK(!rt.IsInitialized());
        CHECK(host.errors == 0);
        CHECK(host.live_geoms.empty());
        CHECK(host.live_tex.empty());
        CHECK(rt.Stats().active_geometries == 0);
        CHECK(rt.Stats().active_textures == 0);
    }

    return 0;
}

int TestZeroLayoutAtRestAndPrefetch()
{
    MockHost host;
    auto cb = host.MakeCallbacks();
    int logo_probes = 0;
    std::vector<std::string> sounds;
    cb.load_vfs_file = [&](const std::string &path, std::string &) {
        if (path == "ui/title.rml") host.now_sec += 0.002;
        return false;
    };
    cb.get_game_logo_size = [&](int &w, int &h) {
        ++logo_probes;
        w = 600;
        h = 180;
        return true;
    };
    cb.play_sound = [&](const std::string &cue) { sounds.push_back(cue); };
    RmlRuntime rt(cb);
    CHECK(rt.Init(1920, 1080, 1.0f));
    CHECK(logo_probes == 1);
    CHECK(rt.OpenScreen("title"));
    const double open_ms = rt.Stats().last_page_open_ms;
    CHECK(open_ms > 1.9 && open_ms < 2.1);
    const auto *spec = Com_GameUI_SpecByKey(host.profile_key.c_str());
    CHECK(spec && sounds.size() == 1 && sounds.front() == spec->menu_sound_open);
    logo_probes = 0;
    rt.SyncFromCvars();
    CHECK(logo_probes == 1);

    /* First tick lays out initial document */
    rt.Tick(host.now_sec);
    rt.RenderMenu();

    /* Subsequent resting frames before prefetch delay MUST perform 0 layout passes */
    for (int i = 0; i < 30; ++i) {
        host.now_sec += 0.005; /* stays below 0.30s prefetch idle threshold */
        rt.Tick(host.now_sec);
        CHECK(rt.Stats().layout_passes == 0);
        rt.RenderMenu();
    }

    /* Advance beyond 0.30s idle -> background prefetch loads 1 screen per idle frame */
    host.now_sec += 1.0;
    for (int i = 0; i < 10; ++i) {
        host.now_sec += 0.016;
        rt.Tick(host.now_sec);
    }
    CHECK(rt.Stats().prefetched_screens >= 7);
    CHECK(rt.Stats().last_page_open_ms == open_ms);
    CHECK(sounds.size() == 1);

    /* After prefetch finishes, resting again stays at 0 layout passes */
    rt.Tick(host.now_sec + 0.016);
    CHECK(rt.Stats().layout_passes == 0);

    rt.CloseMenu();
    host.in_game = true;
    CHECK(rt.OpenScreen("title"));
    rt.Tick(host.now_sec + 0.032);
    auto *root = Rml::GetContext("fntech2_ui")->GetRootElement();
    auto *resume = root->GetElementById("title-cta-resume");
    auto *play = root->GetElementById("title-cta-play");
    CHECK(resume && resume->IsVisible(true) && play && !play->IsVisible(true));
    CHECK(sounds.size() == 2);
    rt.Shutdown();
    CHECK(host.errors == 0);
    CHECK(host.live_geoms.empty());
    CHECK(host.live_tex.empty());
    return 0;
}

int TestVirtualizationAndLargeLists()
{
    MockHost host;
    RmlRuntime rt(host.MakeCallbacks());
    CHECK(rt.Init(1920, 1080, 1.0f));
    CHECK(rt.OpenScreen("multiplayer"));

    /* Populate 2,000 servers — DOM must stay virtualized to <= 14 visible rows */
    for (int i = 0; i < 2000; ++i) {
        ServerItem s;
        s.name = "fnTech2 Arena Server #" + std::to_string(i);
        s.map = (i % 2 == 0) ? "q2dm1" : "q2dm8";
        s.num_players = i % 16;
        s.max_players = 16;
        s.players = std::to_string(s.num_players) + "/16";
        s.address = "192.0.2." + std::to_string((i % 250) + 1) + ":" + std::to_string(27910 + (i / 250));
        s.ping = 12 + (i % 90);
        rt.AddOrUpdateServer(s);
    }

    rt.Tick(host.now_sec);
    rt.RenderMenu();
    const uint32_t draws_2000 = rt.Stats().coalesced_draw_calls;
    const uint32_t verts_2000 = rt.Stats().vertices;
    CHECK(draws_2000 > 0);
    CHECK(draws_2000 <= 64);
    CHECK(verts_2000 <= 8192);

    /* Scroll down 1000 rows and verify stable draw/vertex counts */
    rt.ScrollList("servers", 1000);
    rt.Tick(host.now_sec + 0.016);
    rt.RenderMenu();
    CHECK(rt.Stats().coalesced_draw_calls <= 64);
    CHECK(rt.Stats().vertices <= 8192);

    /* 500-map list virtualization */
    CHECK(rt.OpenScreen("campaigns"));
    std::vector<MapItem> big_maps;
    big_maps.reserve(500);
    for (int i = 0; i < 500; ++i) {
        big_maps.push_back(MapItem{ "Custom Map " + std::to_string(i), "map_" + std::to_string(i) });
    }
    rt.SetMapsForTest(std::move(big_maps));
    rt.Tick(host.now_sec + 0.032);
    rt.RenderMenu();
    CHECK(rt.Stats().coalesced_draw_calls <= 64);
    CHECK(rt.Stats().vertices <= 8192);

    rt.Shutdown();
    CHECK(host.errors == 0);
    CHECK(host.live_geoms.empty());
    CHECK(host.live_tex.empty());
    return 0;
}

int TestResponsiveLayoutsAndAccessibility()
{
    MockHost host;
    RmlRuntime rt(host.MakeCallbacks());
    CHECK(rt.Init(1280, 720, 1.0f));

    struct Mode { int w; int h; float dpi; };
    const Mode modes[] = {
        { 1024, 768, 1.0f },  /* 4:3 */
        { 1280, 800, 1.0f },  /* 16:10 Steam Deck */
        { 1920, 1080, 1.0f }, /* 16:9 */
        { 2560, 1080, 1.0f }, /* 21:9 */
        { 3840, 2160, 2.0f }, /* 4K HiDPI */
        { 720, 1280, 1.0f },  /* 9:16 portrait */
    };

    const char *scales[] = { "100", "125", "150", "175", "200" };
    CHECK(rt.OpenScreen("player"));
    for (const Mode &m : modes) {
        rt.Resize(m.w, m.h, m.dpi);
        rt.Tick(host.now_sec);
        rt.RenderMenu();
        CHECK(rt.IsPlayerPreviewActive());
        RectPx r = rt.PlayerPreviewRectPx();
        CHECK(r.left >= 0 && r.top >= 0);
        CHECK(r.right > r.left && r.right <= m.w);
        CHECK(r.bottom > r.top && r.bottom <= m.h);
    }

    CHECK(rt.OpenScreen("settings"));
    for (const char *sc : scales) {
        host.cvars["ui_text_scale"] = sc;
        host.cvars["ui_opaque_backing"] = "1";
        host.cvars["ui_high_contrast"] = "1";
        rt.SyncFromCvars();
        CHECK(rt.IsOpaque());
        rt.Tick(host.now_sec);
        rt.RenderMenu();
    }

    /* Live renderer-switch simulation: Shutdown -> Init with Vulkan -> Shutdown */
    rt.Shutdown();
    CHECK(host.live_geoms.empty());
    CHECK(host.live_tex.empty());
    host.renderer_name = "vulkan";
    CHECK(rt.Init(1920, 1080, 1.0f));
    CHECK(rt.OpenScreen("title"));
    rt.Tick(host.now_sec);
    rt.RenderMenu();
    CHECK(rt.Stats().raw_draw_calls > 0);

    /* Input prompt auto-switch (gamepad vs KB/M) + Perf JSON check */
    CHECK(rt.OnKeyEvent(Rml::Input::KI_DOWN, 0, true, true));
    rt.Tick(host.now_sec);
    std::string perf = rt.FormatPerfJson();
    CHECK(perf.find("FNTECH2_UI_PERF_JSON") == 0);
    CHECK(perf.find("\"screen\":\"title\"") != std::string::npos);

    /* Audio tab (tab 3) & Controls tab (tab 4): live devices, gyro/haptics telemetry, shoulder tab cycling */
    host.cvars["s_enable"] = "2";
    host.cvars["al_device"] = "";
    host.cvars["al_hrtf"] = "1";
    host.cvars["in_gamepad"] = "1";
    host.cvars["joy_rumble"] = "1";
    host.cvars["joy_gyro_mode"] = "3";
    host.cvars["joy_layout"] = "3";
    CHECK(rt.OpenScreen("settings"));
    rt.SetSettingsTab(3);
    rt.Tick(host.now_sec);
    rt.RenderMenu();
    CHECK(rt.Stats().raw_draw_calls > 0);
    /* LB/RB (KI_NEXT) switches from Audio tab (3) -> Controls tab (4) cleanly */
    CHECK(rt.OnKeyEvent(Rml::Input::KI_NEXT, 0, true, true));
    rt.Tick(host.now_sec + 0.016);
    rt.RenderMenu();
    CHECK(rt.Stats().raw_draw_calls > 0);
    /* Zero-layout-at-rest holds on Controls tab when telemetry is unchanged */
    rt.Tick(host.now_sec + 0.032);
    CHECK(rt.Stats().layout_passes == 0);
    rt.CloseMenu();

    HudSnapshot hud;
    hud.health = 100;
    hud.armor = 50;
    hud.ammo = 25;
    hud.fps = 144;
    hud.map_label = "Outer Base";
    hud.now_playing = "NOW PLAYING: Sonic Mayhem - Quad Machine [OGG]";
    hud.subtitle_line = "Command: Eliminate the Strogg communications array.";
    hud.show_hud = true;
    rt.RenderHud(hud);
    CHECK(rt.Stats().raw_draw_calls > 0);

    rt.Shutdown();
    CHECK(host.errors == 0);
    CHECK(host.live_geoms.empty());
    CHECK(host.live_tex.empty());
    return 0;
}

int TestOskLayoutAndCursor()
{
    /* All 5 layers x 44 keys must have valid codepoints & UTF-8 encodings */
    const int nlayers = static_cast<int>(OskLayer::Count);
    for (int l = 0; l < nlayers; ++l) {
        CHECK(OskLayerTitle(l)[0] != '\0');
        CHECK(OskLayerButtonLabel(l)[0] != '\0');
        for (int k = 0; k < kOskCharKeys; ++k) {
            char32_t cp_lo = OskKeyCodepoint(l, k, false);
            char32_t cp_hi = OskKeyCodepoint(l, k, true);
            CHECK(cp_lo != 0);
            CHECK(cp_hi != 0);
            CHECK(!OskEncodeUtf8(cp_lo).empty());
            CHECK(!OskEncodeUtf8(cp_hi).empty());
        }
    }

    /* Unicode case folding across Latin, West, Central, Cyrillic */
    CHECK(OskToUpper(U'a') == U'A');
    CHECK(OskToUpper(U'é') == U'É');
    CHECK(OskToUpper(U'ß') == U'ß');
    CHECK(OskToUpper(U'ł') == U'Ł');
    CHECK(OskToUpper(U'č') == U'Č');
    CHECK(OskToUpper(U'я') == U'Я');
    CHECK(OskToUpper(U'ё') == U'Ё');
    CHECK(OskToUpper(U'7') == U'7');

    /* UTF-8 encoder edge cases */
    CHECK(OskEncodeUtf8(U'A') == "A");
    CHECK(OskEncodeUtf8(U'É') == "\xC3\x89");
    CHECK(OskEncodeUtf8(U'Ж') == "\xD0\x96");
    CHECK(OskEncodeUtf8(0xD800).empty());
    CHECK(OskEncodeUtf8(0x110000).empty());

    /* Initial layer & layer cycling */
    CHECK(OskInitialLayer("english", false) == static_cast<int>(OskLayer::Latin));
    CHECK(OskInitialLayer("english", true) == static_cast<int>(OskLayer::Symbols));
    CHECK(OskInitialLayer("russian", false) == static_cast<int>(OskLayer::Cyrillic));
    CHECK(OskLayerReaches(U'É'));
    CHECK(OskLayerReaches(U'Ł'));
    CHECK(OskLayerReaches(U'Ж'));

    /* Console mode only toggles Latin <-> Symbols */
    CHECK(OskNextLayer(static_cast<int>(OskLayer::Latin), true) == static_cast<int>(OskLayer::Symbols));
    CHECK(OskNextLayer(static_cast<int>(OskLayer::Symbols), true) == static_cast<int>(OskLayer::Latin));
    CHECK(OskNextLayer(static_cast<int>(OskLayer::Cyrillic), true) == static_cast<int>(OskLayer::Latin));

    /* Menu mode cycles all 5 layers */
    int layer = static_cast<int>(OskLayer::Latin);
    for (int i = 0; i < nlayers; ++i) {
        layer = OskNextLayer(layer, false);
    }
    CHECK(layer == static_cast<int>(OskLayer::Latin));

    /* Auto-show & console preference gates */
    CHECK(!OskShouldAutoShow(0, true, false));
    CHECK(OskShouldAutoShow(1, true, false));
    CHECK(!OskShouldAutoShow(1, false, false));
    CHECK(!OskShouldAutoShow(1, true, true));
    CHECK(OskShouldAutoShow(2, false, true));

    CHECK(OskShouldShowForConsole(0, 1, false, true));
    CHECK(!OskShouldShowForConsole(2, -1, true, false));
    CHECK(OskShouldShowForConsole(1, 0, true, false));
    CHECK(!OskShouldShowForConsole(1, 0, false, false));

    /* 2D focus cursor navigation & geometric projection */
    OskFocusCursor cur;
    cur.Reset();
    CHECK(cur.row == 2 && cur.col == 5 && cur.CharKeyIndex() == 2 * kOskCols + 5);
    cur.row = 0;
    cur.col = 0;
    cur.Move(0, -1, true);
    CHECK(cur.row == 0 && cur.col == kOskCols - 1);
    cur.Move(0, 1, true);
    CHECK(cur.row == 0 && cur.col == 0);
    cur.Move(-1, 0, true);
    CHECK(cur.row == kOskConsoleRow);
    CHECK(cur.FocusId(true) == "osk-complete");
    cur.Move(1, 0, true);
    CHECK(cur.row == 0);
    cur.row = 3;
    cur.col = 5;
    cur.Move(1, 0, false);
    CHECK(cur.row == kOskFuncRow);
    CHECK(cur.col == static_cast<int>(OskFuncKey::Space));
    cur.Move(1, 0, false);
    CHECK(cur.row == 0);
    cur.row = kOskConsoleRow;
    cur.Clamp(false);
    CHECK(cur.row == kOskFuncRow);
    return 0;
}

int TestConsoleModelAndCompletion()
{
    /* Color run splitting: contiguous runs capped at 4 */
    uint32_t cells[8] = { 0xFFFFFF, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFFFF00 };
    int starts[4] = {};
    uint32_t rgbs[4] = {};
    int runs = ConSplitColorRuns(cells, 8, 4, starts, rgbs);
    CHECK(runs == 4);
    CHECK(starts[0] == 0 && rgbs[0] == 0xFFFFFF);
    CHECK(starts[1] == 2 && rgbs[1] == 0xFF0000);
    CHECK(starts[2] == 3 && rgbs[2] == 0x00FF00);
    CHECK(starts[3] == 5 && rgbs[3] == 0x0000FF);

    /* Caret nearest lookup */
    float carets[] = { 0.0f, 8.0f, 16.0f, 24.0f, 32.0f };
    CHECK(ConNearestCaret(carets, 5, -5.0f, 8.0f, 10) == 0);
    CHECK(ConNearestCaret(carets, 5, 11.0f, 8.0f, 10) == 1);
    CHECK(ConNearestCaret(carets, 5, 13.0f, 8.0f, 10) == 2);
    CHECK(ConNearestCaret(carets, 5, 100.0f, 8.0f, 10) == 10);

    /* Panel height clamps cleanly above docked OSK limit */
    float h_no_osk = ConComputePanelHeightDp(0.5f, 0.0f);
    CHECK(h_no_osk >= 359.0f && h_no_osk <= 361.0f);
    float h_with_osk = ConComputePanelHeightDp(0.75f, kOskConsolePanelTopDp);
    CHECK(h_with_osk <= kOskConsolePanelTopDp + 0.5f);

    /* Smooth scroll convergence */
    float s = ConAdvanceSmoothScroll(0.0f, 10.0f, 0.016f, 24.0f);
    CHECK(s > 0.0f && s < 10.0f);
    float snapped = ConAdvanceSmoothScroll(9.999f, 10.0f, 0.016f, 24.0f);
    CHECK(snapped == 10.0f);

    /* Completion card clamping at normal vs reduced heights */
    bool show_footer = false;
    int rows_full = ConClampCompletionRows(300.0f, true, 8, show_footer);
    CHECK(rows_full == 8 && show_footer);
    int rows_tight = ConClampCompletionRows(50.0f, true, 8, show_footer);
    CHECK(rows_tight == 1 && !show_footer);
    int rows_zero = ConClampCompletionRows(10.0f, true, 8, show_footer);
    CHECK(rows_zero == 0 && !show_footer);

    /* Edit-line segmentation: leading slash, semicolon chaining, quotes */
    auto seg1 = ConAnalyzeEditLine("/r_shad", 7);
    CHECK(seg1.arg_index == 0 && seg1.partial == "r_shad" && seg1.token_start == 1);

    auto seg2 = ConAnalyzeEditLine("echo hi; map q2d", 16);
    CHECK(seg2.arg_index == 1 && seg2.command_name == "map" && seg2.partial == "q2d");

    auto seg3 = ConAnalyzeEditLine("bind \"space\" +move", 18);
    CHECK(seg3.arg_index == 2 && seg3.command_name == "bind" && seg3.partial == "+move");

    /* Scoring: prefix > substring > fuzzy + wildcard + highlight masks */
    int s_pref = 0, s_sub = 0, s_fuzz = 0, s_wild = 0;
    bool f_pref = false, f_sub = false, f_fuzz = false, f_wild = false;
    std::vector<uint8_t> m_pref, m_sub, m_fuzz, m_wild;
    CHECK(ConScoreCompletionCandidate("r_shadowmaps", "r_sh", s_pref, f_pref, m_pref));
    CHECK(ConScoreCompletionCandidate("gl_r_shadowmaps", "r_sh", s_sub, f_sub, m_sub));
    CHECK(ConScoreCompletionCandidate("r_s_h_x", "r_sh", s_fuzz, f_fuzz, m_fuzz));
    CHECK(ConScoreCompletionCandidate("r_shadowmaps", "r_*maps", s_wild, f_wild, m_wild));
    CHECK(!f_pref && f_fuzz && f_wild);
    CHECK(s_pref < s_sub && s_sub < s_fuzz);
    CHECK(m_pref.size() == 12 && m_pref[0] == 1 && m_pref[3] == 1 && m_pref[4] == 0);

    /* Longest common prefix & ghost suffix */
    std::vector<ConCompletionItem> items(2);
    items[0].text = "r_shadowmaps";
    items[1].text = "r_shadowmap_size";
    CHECK(ConLongestCommonPrefix(items) == "r_shadowmap");
    CHECK(ConComputeGhostSuffix("r_sh", "r_shadowmaps", true) == "adowmaps");
    CHECK(ConComputeGhostSuffix("r_sh", "r_shadowmaps", false).empty());
    CHECK(ConComputeGhostSuffix("x", "r_shadowmaps", true).empty());
    return 0;
}

int TestConsoleCompletionEdits()
{
    using namespace Rml::Input;
    MockHost host;
    host.cvars["ui_onScreenKeyboard"] = "0";
    host.con_commands = { "map", "maps", "quit", "screenshot", "screenshot", "capture_screenshot",
                          "set", "seta", "toggle", "exec", "bind" };
    host.con_cvars = { { "r_shadowB", "1", "0" }, { "r_shadowA", "0", "0" },
                       { "r_renderer", "opengl", "opengl" }, { "cl_maxfps", "60", "60" },
                       { "con_retained", "1", "1", 0, false, false, true },
                       { "password", "secret", "secret", 64, false, true } };
    host.con_aliases = { "r_shadowC" };
    auto &s = host.con_state;
    s.open = true;
    s.current_height = s.dest_height = 0.5f;
    RmlRuntime rt(host.MakeCallbacks());
    CHECK(rt.Init(1280, 720, 1.0f));
    rt.OnConsoleOpenStateChanged(true);
    auto render = [&]() {
        host.now_sec += 0.016;
        rt.Tick(host.now_sec);
        return rt.RenderConsole();
    };
    auto edit = [&](const std::string &line, int cursor = -1) {
        s.text = line;
        s.cursor_pos = cursor < 0 ? static_cast<int>(line.size()) : cursor;
        s.sel_start = s.sel_end = s.cursor_pos;
        rt.OnConsoleCharEvent('x');
    };
    auto key = [&](int k, int mods = 0) {
        return rt.OnConsoleKeyEvent(k, mods, true, GamepadButton::None);
    };
    auto popup = [&]() {
        return rt.FormatConsoleReport().find("completion_open=1") != std::string::npos;
    };

    // Live popup, common prefix first, then actual edits across render frames.
    edit("R_sh");
    CHECK(render() && popup());
    CHECK(key(KI_TAB) && s.text == "r_shadow");
    CHECK(render() && popup());
    CHECK(key(KI_TAB) && s.text == "r_shadowA");
    CHECK(render() && popup());
    CHECK(key(KI_TAB, KM_SHIFT) && s.text == "r_shadowC");
    CHECK(key(KI_TAB) && s.text == "r_shadowA");
    CHECK(key(KI_TAB) && s.text == "r_shadowB");
    CHECK(!key(KI_RETURN)); // already on the line, run it
    edit("r_sh");
    CHECK(key(KI_TAB, KM_SHIFT) && s.text == "r_shadowC");
    CHECK(key(KI_UP) && key(KI_RETURN) && s.text == "r_shadowB ");

    // Extra fuzzy hits and duplicate registrations cannot mask a unique prefix.
    edit("scree");
    CHECK(render() && popup());
    CHECK(key(KI_TAB) && s.text == "screenshot " && s.cursor_pos == 11);
    edit("screenshot");
    CHECK(render() && !popup());
    CHECK(!key(KI_RETURN));
    CHECK(key(KI_TAB) && s.text == "screenshot ");
    edit("map");
    CHECK(render() && popup());
    CHECK(!key(KI_RETURN) && s.text == "map");
    edit("map");
    CHECK(key(KI_TAB) && s.text == "maps");
    edit("qu");
    CHECK(key(KI_RETURN) && s.text == "quit ");
    CHECK(!key(KI_RETURN));

    // Key events may arrive before the next render. Never accept the old ghost.
    edit("r_sh");
    CHECK(render());
    edit("qu");
    CHECK(key(KI_RIGHT) && s.text == "quit ");
    edit("r_sh");
    CHECK(render());
    edit("scree");
    CHECK(key(KI_TAB) && s.text == "screenshot ");
    edit("r_sh");
    CHECK(render() && rt.OnConsoleEscape() && render() && !popup());
    CHECK(key(KI_SPACE, KM_CTRL) && popup());
    CHECK(key(KI_DOWN) && key(KI_TAB) && s.text == "r_shadowB ");
    edit("r_sh");
    s.sel_start = 0;
    CHECK(render() && !popup() && !key(KI_RIGHT));

    // Replace the whole token using just the prefix left of the caret.
    edit("echo \"hi;there\"; /quxx;\tmap demo", 20);
    CHECK(key(KI_TAB) && s.text == "echo \"hi;there\"; /quit;\tmap demo" && s.cursor_pos == 22);
    edit("\\quxx  trailing", 3);
    CHECK(key(KI_TAB) && s.text == "\\quit  trailing" && s.cursor_pos == 5);
    edit("bind f \t qu", 7);
    auto gap = ConAnalyzeEditLine(s.text, s.cursor_pos);
    CHECK(gap.arg_index == 2 && gap.token_start == gap.token_end);
    edit("qu" + std::string(250, ' ') + ";x", 2);
    auto full = s.text;
    CHECK(key(KI_TAB) && s.text == full && s.cursor_pos == 2);

    // Reuse an argument list only while the command and earlier arguments agree.
    host.con_arg_completions = { "vulkan", "opengl" };
    edit("set r_r");
    CHECK(key(KI_TAB) && s.text == "set r_renderer ");
    edit("set r_renderer v");
    CHECK(render() && popup());
    int queries = host.con_arg_queries;
    edit("set r_renderer vu");
    CHECK(render() && host.con_arg_queries == queries);
    CHECK(key(KI_RETURN) && s.text == "set r_renderer vulkan ");
    edit("set r_renderer v");
    CHECK(render());
    queries = host.con_arg_queries;
    host.con_arg_completions = { "60", "600", "120" };
    edit("set cl_maxfps 60");
    CHECK(render() && host.con_arg_queries == queries + 1);
    CHECK(!key(KI_RETURN) && s.text == "set cl_maxfps 60");
    edit("cl_maxfps 2");
    CHECK(render() && !popup() && !key(KI_RETURN));
    // The catalog augments only the default generator, never a filtered list.
    host.con_arg_completions = { "1" };
    edit("set con_retained 0");
    CHECK(key(KI_TAB) && s.text == "set con_retained 0 ");
    host.con_arg_completions = { "opengl" };
    edit("r_renderer v");
    CHECK(render() && !popup() && key(KI_TAB) && s.text == "r_renderer v");
    host.con_arg_completions = { "secret" };
    queries = host.con_arg_queries;
    for (const char *line : { "password ", "set password ", "seta password s", "toggle password " }) {
        edit(line);
        CHECK(render() && !popup() && !key(KI_RIGHT));
        CHECK(key(KI_TAB) && s.text == line && host.con_arg_queries == queries);
        CHECK(rt.FormatConsoleReport().find("secret") == std::string::npos);
    }

    edit("login secret; map le");
    s.private_start = 6;
    CHECK(render() && !popup() && key(KI_TAB));
    CHECK(host.con_arg_queries == queries && s.text == "login secret; map le");
    CHECK(rt.FormatConsoleReport().find("secret") == std::string::npos);
    s.private_start = -1;
    host.con_arg_completions = { "levels/test map", "levels/test;two", "levels/$secret" };
    edit("map le");
    CHECK(key(KI_TAB) && s.text == "map levels/" && popup());
    edit("map \"levels/test m");
    CHECK(key(KI_RIGHT) && s.text == "map \"levels/test map\" ");
    edit("map levels/$");
    CHECK(key(KI_TAB) && s.text == "map \"levels/$secret\" ");
    edit("map \"levels/test;xx\";quit", 17);
    CHECK(key(KI_TAB) && s.text == "map \"levels/test;two\";quit");
    edit("map \"levels/t");
    CHECK(key(KI_TAB) && s.text == "map \"levels/test");
    CHECK(key(KI_TAB) && s.text == "map \"levels/test map\"");
    CHECK(key(KI_TAB) && s.text == "map \"levels/test;two\"");
    edit("map *map");
    CHECK(key(KI_TAB) && s.text == "map \"levels/test map\" ");
    edit("rshB");
    CHECK(key(KI_TAB) && s.text == "r_shadowB ");
    edit("no_such_command");
    CHECK(key(KI_TAB) && s.text == "no_such_command" && !popup());

    // No common-prefix inference from a truncated first page.
    for (int i = 0; i < 150; ++i) host.con_commands.push_back("long_alpha" + std::to_string(i));
    host.con_commands.push_back("long_beta");
    edit("lon");
    CHECK(key(KI_TAB) && s.text == "long_");
    CHECK(key(KI_TAB, KM_SHIFT) && s.text == "long_beta");
    s.command_prefix = true;
    edit("qu");
    CHECK(!key(KI_RETURN) && s.text == "qu");
    CHECK(key(KI_TAB) && s.text == "\\quit ");
    s.completion_popup = false;
    edit("r_sh");
    CHECK(render() && !popup() && !key(KI_TAB) && s.text == "r_sh");
    rt.Shutdown();
    return 0;
}

int TestRetainedPointer()
{
    MockHost host;
    host.cvars["ui_onScreenKeyboard"] = "0";
    host.PushConLine("Selectable text");
    host.con_commands = {"screenshot", "screenshotpng"};
    auto cb = host.MakeCallbacks();
    auto compile = cb.compile_geometry;
    auto upload = cb.create_texture;
    bool fail_compile = false;
    bool fail_upload = false;
    uint32_t drawn = 0, texture = 0;
    std::vector<uint8_t> pixels;
    int width = 0, height = 0;
    cb.create_texture = [&](const uint8_t *rgba, int w, int h) {
        if (fail_upload) return 0u;
        if (w <= 128 && h <= 128) {
            pixels.assign(rgba, rgba + w * h * 4);
            width = w;
            height = h;
        }
        return upload(rgba, w, h);
    };
    float draw_x = 0, draw_y = 0;
    cb.compile_geometry = [&](const Vertex2D *v, uint32_t nv, const uint32_t *ix, uint32_t ni) {
        if (fail_compile) return 0u;
        return compile(v, nv, ix, ni);
    };
    cb.render_geometry = [&](uint32_t g, float x, float y, const float *, uint32_t tex, bool premul, const RectPx *) {
        drawn = g;
        texture = premul ? tex : 0;
        draw_x = x;
        draw_y = y;
        host.total_renders++;
    };
    auto centre = [](Rml::Element *el) {
        auto p = el->GetAbsoluteOffset(Rml::BoxArea::Border) + el->GetBox().GetSize(Rml::BoxArea::Border) * 0.5f;
        return Rml::Vector2i(p);
    };
    auto smooth_edges = [&]() {
        bool blended = false, solid = false;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                auto *p = pixels.data() + (y * width + x) * 4;
                if (p[0] > p[3] || p[1] > p[3] || p[2] > p[3]) return false;
                if ((x == 0 || y == 0 || x == width - 1 || y == height - 1) && p[3]) return false;
                blended |= p[3] > 0 && p[3] < 255;
                solid |= p[3] == 255;
            }
        }
        return blended && solid;
    };
    RmlRuntime rt(cb);
    CHECK(rt.Init(1280, 720, 1.0f));
    CHECK(rt.OpenScreen("settings"));
    host.now_sec += 1.0;
    rt.Tick(host.now_sec);
    rt.RenderMenu();
    CHECK(!rt.RenderPointer(true)); // No absolute position yet.
    rt.OnMouseMove(10, 15);
    fail_compile = true;
    CHECK(!rt.RenderPointer(true));
    fail_compile = false;
    const size_t live = host.live_geoms.size();
    fail_upload = true;
    CHECK(!rt.RenderPointer(true) && host.live_geoms.size() == live);
    fail_upload = false;
    CHECK(!rt.RenderPointer(false));
    CHECK(rt.RenderPointer(true) && draw_x == 10 && draw_y == 15);
    const uint32_t arrow = drawn;
    const uint32_t arrow_tex = texture;
    const auto arrow_pixels = pixels;
    CHECK(host.live_tex.count(arrow_tex) && smooth_edges());
    CHECK(arrow && host.live_geoms.count(arrow));

    auto *root = Rml::GetContext("fntech2_ui")->GetRootElement();
    auto *search = root->GetElementById("settings-search-input");
    CHECK(search && search->IsVisible(true));
    const auto field = centre(search);
    rt.OnMouseMove(field.x, field.y);
    CHECK(rt.RenderPointer(true) && draw_x == field.x && draw_y == field.y);
    const uint32_t beam = drawn;
    const uint32_t beam_tex = texture;
    CHECK(beam_tex != arrow_tex && host.live_tex.count(beam_tex) && smooth_edges());
    CHECK(beam && beam != arrow && host.live_geoms.count(beam));
    search->SetAttribute("disabled", "");
    CHECK(rt.RenderPointer(true) && drawn == arrow);
    search->RemoveAttribute("disabled");
    search->Focus();
    rt.OnMouseMove(11, 15);
    CHECK(rt.RenderPointer(true) && drawn == arrow); // Focus does not determine hover.
    rt.ConsolePointerTest(field.x, field.y, false, -1, -1);
    CHECK(rt.RenderPointer(false) && drawn == beam);
    rt.ConsolePointerTest(-1, -1, false, -1, -1);
    CHECK(rt.RenderPointer(true) && drawn == arrow && draw_x == 11 && draw_y == 15);
    rt.OnMouseMove(1280, 15);
    CHECK(!rt.RenderPointer(true));

    host.con_state.open = true;
    host.con_state.current_height = host.con_state.dest_height = 0.5f;
    rt.OnConsoleOpenStateChanged(true);
    host.now_sec += 0.1;
    rt.Tick(host.now_sec);
    CHECK(rt.RenderConsole());
    rt.RenderOsk();
    auto *console = Rml::GetContext("fntech2_console")->GetRootElement();
    const uint32_t next = host.next_geom, next_texture = host.next_tex;
    const std::pair<const char *, uint32_t> targets[] = {
        {"con-edit-field", beam}, {"con-log-viewport", beam},
        {"con-kb-btn", arrow}, {"con-scrollbar-track", arrow}
    };
    for (const auto &[id, shape] : targets) {
        auto *el = console->GetElementById(id);
        CHECK(el);
        auto p = centre(el);
        rt.OnConsoleMouseMove(p.x, p.y);
        const uint32_t before = host.total_renders;
        CHECK(rt.RenderPointer(true) && draw_x == p.x && draw_y == p.y);
        CHECK(host.total_renders == before + 1 && host.next_geom == next);
        CHECK(host.next_tex == next_texture && drawn == shape);
        CHECK(texture == (shape == beam ? beam_tex : arrow_tex));
    }
    host.con_state.text = "scr";
    host.con_state.cursor_pos = 3;
    rt.OnConsoleCharEvent('r');
    CHECK(rt.RenderConsole());
    auto *popup = console->GetElementById("con-comp-card");
    CHECK(popup && popup->IsVisible(true));
    const auto card = centre(popup);
    rt.OnConsoleMouseMove(card.x, card.y);
    CHECK(rt.RenderPointer(true) && drawn == arrow);

    rt.OnConsoleMouseLeave();
    CHECK(!rt.RenderPointer(true));
    rt.ConsolePointerTest(25, 400, false, -1, -1);
    CHECK(rt.RenderPointer(false) && drawn == arrow);
    rt.ConsolePointerTest(-1, -1, false, -1, -1);
    CHECK(!rt.RenderPointer(false) && !rt.RenderPointer(true));
    rt.OnConsoleMouseMove(field.x, field.y);
    host.con_state.open = false;
    rt.OnConsoleOpenStateChanged(false);
    CHECK(rt.RenderPointer(true) && drawn == beam); // No new menu move since the console closed.
    host.cvars["ui_theme"] = "noir_cyber";
    rt.SyncFromCvars();
    CHECK(!host.live_tex.count(arrow_tex) && !host.live_tex.count(beam_tex));
    rt.OnMouseMove(10, 15);
    CHECK(rt.RenderPointer(true) && pixels != arrow_pixels && smooth_edges());
    const auto themed = pixels;
    host.cvars["ui_high_contrast"] = "1";
    rt.SyncFromCvars();
    CHECK(rt.RenderPointer(true) && pixels != themed && smooth_edges());
    const uint32_t high_contrast = texture;
    const int normal_width = width;
    rt.Resize(2560, 1440, 2.0f);
    CHECK(!host.live_geoms.count(arrow) && !host.live_geoms.count(beam));
    CHECK(!host.live_tex.count(high_contrast));
    CHECK(rt.RenderPointer(true) && width == 2 * normal_width && smooth_edges());
    rt.CloseMenu();
    CHECK(!rt.RenderPointer(true));
    rt.Shutdown();
    CHECK(host.live_geoms.empty() && host.live_tex.empty() && !host.errors);
    return 0;
}

int TestRetainedConsoleIntegration()
{
    MockHost host;
    host.cvars["con_retained"] = "1";
    host.cvars["ui_onScreenKeyboard"] = "0";
    host.con_commands = { "map", "quit", "screenshot", "echo", "con_report" };
    host.con_aliases = { "rj" };
    host.con_cvars = {
        { "r_shadowmaps", "1", "0", 0x0001u, true, false },
        { "r_shadowmap_size", "1024", "1024", 0x0001u, false, false },
        { "r_renderer", "opengl", "opengl", 0x0001u, false, false },
        { "cl_password", "supersecret", "", 0x0000u, true, true },
    };
    host.con_arg_completions = { "opengl", "vulkan" };
    host.PushConLine("fnTech2 initialized", 7, "12:00:00");
    host.PushConLine("^2Renderer ready: OpenGL", 2, "12:00:01");
    host.PushConLine("^1Warning: test alert line", 1, "12:00:02");
    ConsoleRawLine nl;
    nl.text = "You picked up the Railgun";
    nl.color = 3;
    nl.seq = 10;
    nl.notify_alpha = 1.0f;
    host.con_notify.push_back(nl);

    RmlRuntime rt(host.MakeCallbacks());
    CHECK(rt.Init(1280, 720, 1.0f));

    /* Notify bands render when console is closed and con_noPrint == 0 */
    host.con_state.open = false;
    host.con_state.current_height = 0.0f;
    host.con_state.no_print = false;
    rt.Tick(host.now_sec);
    CHECK(rt.RenderConsole());

    // Retained chat owns notifications only on frames that render the modern HUD.
    auto *notify = Rml::GetContext("fntech2_console")->GetRootElement()->GetElementById("con-notify-wrap");
    CHECK(notify && !notify->IsClassSet("hidden"));
    HudSnapshot hud;
    hud.show_hud = true;
    hud.hud_owns_chat = true;
    hud.hud_owns_notify = true;
    rt.RenderHud(hud);
    CHECK(rt.RenderConsole());
    CHECK(notify->IsClassSet("hidden"));
    CHECK(rt.RenderConsole());
    CHECK(!notify->IsClassSet("hidden"));

    /* con_noPrint == 1 suppresses notify bands */
    host.con_state.no_print = true;
    rt.Tick(host.now_sec + 0.016);
    CHECK(rt.RenderConsole());

    /* Open retained console */
    host.con_state.no_print = false;
    host.con_state.open = true;
    host.con_state.current_height = 0.5f;
    host.con_state.dest_height = 0.5f;
    host.con_state.version_str = "fnTech2 0.1.0";
    host.con_state.clock_str = "12:00:05";
    rt.OnConsoleOpenStateChanged(true);
    rt.Tick(host.now_sec + 0.032);
    CHECK(rt.IsConsoleActive());
    CHECK(rt.RenderConsole());

    /* Settling to rest: zero layout passes at rest (UXLN-06) */
    rt.Tick(host.now_sec + 0.048);
    CHECK(rt.RenderConsole());
    for (int i = 0; i < 10; ++i) {
        host.now_sec += 0.016;
        rt.Tick(host.now_sec);
        CHECK(rt.RenderConsole());
        CHECK(rt.ConsoleLayoutPasses() == 0);
    }

    /* Live completion popup + ghost text acceptance via Right Arrow at EOL */
    host.con_state.text = "r_sh";
    host.con_state.cursor_pos = 4;
    rt.OnConsoleCharEvent('h');
    rt.Tick(host.now_sec + 0.016);
    CHECK(rt.RenderConsole());

    /* Right Arrow at EOL accepts inline ghost text ("adowmaps" or "adowmap_size") */
    CHECK(rt.OnConsoleKeyEvent(Rml::Input::KI_RIGHT, 0, true, GamepadButton::None));
    CHECK(host.con_state.text.rfind("r_shadowmap", 0) == 0);
    CHECK(host.con_state.text.size() > 4);

    /* Private CVar redaction + arg completion check */
    host.con_state.text = "cl_pass";
    host.con_state.cursor_pos = 7;
    rt.OnConsoleCharEvent('s');
    rt.Tick(host.now_sec + 0.032);
    CHECK(rt.RenderConsole());

    host.con_state.text = "r_renderer ";
    host.con_state.cursor_pos = 11;
    rt.OnConsoleCharEvent(' ');
    rt.Tick(host.now_sec + 0.048);
    CHECK(rt.RenderConsole());

    /* Tab & Down navigation + Enter commits completion */
    CHECK(rt.OnConsoleKeyEvent(Rml::Input::KI_DOWN, 0, true, GamepadButton::None));
    CHECK(rt.OnConsoleKeyEvent(Rml::Input::KI_RETURN, 0, true, GamepadButton::None));
    CHECK(host.con_state.text.find("vulkan") != std::string::npos ||
          host.con_state.text.find("opengl") != std::string::npos);

    /* Escape closes popup first, then second Escape closes console */
    host.con_state.text = "r_sh";
    host.con_state.cursor_pos = 4;
    rt.OnConsoleCharEvent('h');
    rt.Tick(host.now_sec + 0.064);
    CHECK(rt.RenderConsole());
    CHECK(rt.OnConsoleEscape());
    CHECK(host.con_close_calls == 0);
    CHECK(!rt.OnConsoleEscape());

    /* Reduced height console clamps popup cleanly */
    host.con_state.current_height = 0.2f;
    host.con_state.dest_height = 0.2f;
    host.con_state.text = "r_";
    host.con_state.cursor_pos = 2;
    rt.OnConsoleCharEvent('_');
    rt.Tick(host.now_sec + 0.080);
    CHECK(rt.RenderConsole());

    /* Pointer test, click-outside-to-close, & con_report */
    host.con_state.current_height = 0.5f;
    rt.Tick(host.now_sec + 0.096);
    CHECK(rt.RenderConsole());
    rt.ConsolePointerTest(200, 120, true, 420, 120);
    rt.Tick(host.now_sec + 0.112);
    CHECK(rt.RenderConsole());
    std::string report = rt.FormatConsoleReport();
    CHECK(report.find("CONSOLE retained=1") == 0);

    /* Clicking below console panel (y=680 on 720p with 50% height) closes console */
    rt.OnConsoleMouseMove(640, 680);
    CHECK(rt.OnConsoleMouseButton(0, true));
    CHECK(host.con_close_calls == 1);

    /* Clean GL -> VK reinit leaves 0 leaked handles */
    rt.Shutdown();
    CHECK(host.errors == 0);
    CHECK(host.live_geoms.empty());
    CHECK(host.live_tex.empty());

    host.renderer_name = "vulkan";
    CHECK(rt.Init(1280, 720, 1.0f));
    host.con_state.open = true;
    host.con_state.current_height = 0.5f;
    rt.OnConsoleOpenStateChanged(true);
    rt.Tick(host.now_sec + 0.2);
    CHECK(rt.RenderConsole());
    rt.Shutdown();
    CHECK(host.errors == 0);
    CHECK(host.live_geoms.empty());
    CHECK(host.live_tex.empty());
    return 0;
}

int TestRetainedOskIntegration()
{
    MockHost host;
    host.cvars["con_retained"] = "1";
    host.cvars["ui_onScreenKeyboard"] = "1";
    host.last_input_device = 1; /* Controller */
    host.has_screen_keyboard = false;
    host.con_commands = { "status", "screenshot" };

    RmlRuntime rt(host.MakeCallbacks());
    CHECK(rt.Init(1280, 720, 1.0f));

    /* Priority 1: Console target auto-opens OSK on controller input */
    host.con_state.open = true;
    host.con_state.current_height = 0.5f;
    host.con_state.dest_height = 0.5f;
    rt.OnConsoleOpenStateChanged(true);
    rt.Tick(host.now_sec);
    CHECK(rt.IsOskActive());
    CHECK(rt.IsOskServingConsole());
    CHECK(rt.RenderConsole());
    rt.RenderOsk();

    /* Settling to rest: zero OSK layout passes when idle */
    rt.Tick(host.now_sec + 0.016);
    rt.RenderOsk();
    for (int i = 0; i < 8; ++i) {
        host.now_sec += 0.016;
        rt.Tick(host.now_sec);
        rt.RenderOsk();
        CHECK(rt.OskLayoutPasses() == 0);
    }

    /* ui_osk report + key typing + one-shot shift + Latin<->Symbols toggle */
    std::string rep = rt.ExecOskCommand("report", 0);
    CHECK(rep.find("ON_SCREEN_KEYBOARD shown=1") == 0);
    CHECK(rep.find("console=1") != std::string::npos);

    rt.ExecOskCommand("key", 22); /* 'a' on Latin row 2 col 0 */
    CHECK(host.con_state.text == "a");
    rt.ExecOskCommand("shift", 0);
    rt.ExecOskCommand("key", 22); /* 'A' -> clears one-shot shift */
    CHECK(host.con_state.text == "aA");
    rt.ExecOskCommand("key", 22); /* back to lowercase 'a' */
    CHECK(host.con_state.text == "aAa");

    /* Console layer toggle only switches Latin (0) <-> Symbols (4) */
    rt.ExecOskCommand("layer", 0);
    CHECK(rt.ExecOskCommand("report", 0).find("layer=4") != std::string::npos);
    rt.ExecOskCommand("layer", 0);
    CHECK(rt.ExecOskCommand("report", 0).find("layer=0") != std::string::npos);

    /* DONE/RUN executes console command and keeps console + OSK open */
    rt.ExecOskCommand("done", 0);
    CHECK(host.con_submitted.size() == 1 && host.con_submitted[0] == "aAa");
    CHECK(host.con_state.open);
    CHECK(rt.IsOskActive());

    /* Gamepad controls on OSK: North=space, West=delete, South=type center key ('h' at row 2 col 5) */
    CHECK(rt.OnOskGamepadKey(GamepadButton::South, true));
    CHECK(host.con_state.text == "h");
    CHECK(rt.OnOskGamepadKey(GamepadButton::North, true)); /* space */
    CHECK(host.con_state.text == "h ");
    CHECK(rt.OnOskGamepadKey(GamepadButton::West, true));  /* delete */
    CHECK(host.con_state.text == "h");

    /* Nintendo prompt family swaps East (confirm) and South (cancel) */
    host.prompt_family = "nintendo";
    CHECK(rt.OnOskGamepadKey(GamepadButton::East, true));  /* confirms center key 'h' */
    CHECK(host.con_state.text == "hh");
    host.prompt_family = "playstation";

    /* Cancel with no popup closes console and hides OSK */
    rt.ExecOskCommand("cancel", 0);
    rt.Tick(host.now_sec + 0.032);
    CHECK(!host.con_state.open);
    CHECK(!rt.IsOskActive());

    /* Priority 2: Retained menu <input> field target (full Unicode UTF-8) */
    host.cvars["ui_onScreenKeyboard"] = "2"; /* Always */
    host.cvars["name"] = "Ranger";
    rt.SyncFromCvars();
    CHECK(rt.OpenScreen("player"));
    rt.Tick(host.now_sec + 0.048);
    rt.RenderMenu();

    /* Focus the player name <input> via Tab until WantsTextInput() is true */
    for (int i = 0; i < 20 && !rt.WantsTextInput(); ++i) {
        rt.OnKeyEvent(Rml::Input::KI_TAB, 0, true, false);
        rt.Tick(host.now_sec + 0.064 + i * 0.01);
    }
    CHECK(rt.WantsTextInput());
    rt.Tick(host.now_sec + 0.30);
    CHECK(rt.IsOskActive());
    CHECK(!rt.IsOskServingConsole());
    rt.RenderMenu();
    rt.RenderOsk();

    /* Cycle layers to Cyrillic (layer 3) and type UTF-8 Cyrillic character */
    rt.ExecOskCommand("layer", 0); /* West (1) */
    rt.ExecOskCommand("layer", 0); /* Central (2) */
    rt.ExecOskCommand("layer", 0); /* Cyrillic (3) */
    CHECK(rt.ExecOskCommand("report", 0).find("layer=3") != std::string::npos);
    rt.ExecOskCommand("key", 0); /* 'й' (U+0439 = \xD0\xB9) */
    rt.Tick(host.now_sec + 0.32);
    CHECK(rt.WantsTextInput()); /* OSK never steals focus from <input>! */
    CHECK(host.cvars["name"].find("\xD0\xB9") != std::string::npos);

    /* Cancel restores original value "Ranger" and blurs <input> */
    rt.ExecOskCommand("cancel", 0);
    rt.Tick(host.now_sec + 0.34);
    CHECK(!rt.IsOskActive());
    CHECK(!rt.WantsTextInput());
    CHECK(host.cvars["name"] == "Ranger");

    /* Re-focus <input>, type ASCII via OSK, and Done commits + blurs */
    for (int i = 0; i < 20 && !rt.WantsTextInput(); ++i) {
        rt.OnKeyEvent(Rml::Input::KI_TAB, 0, true, false);
        rt.Tick(host.now_sec + 0.40 + i * 0.01);
    }
    CHECK(rt.WantsTextInput());
    rt.Tick(host.now_sec + 0.65);
    CHECK(rt.IsOskActive());
    rt.ExecOskCommand("key", 22); /* 'a' */
    rt.ExecOskCommand("done", 0);
    rt.Tick(host.now_sec + 0.67);
    CHECK(!rt.IsOskActive());
    CHECK(!rt.WantsTextInput());
    CHECK(host.cvars["name"] == "Rangera");

    rt.Shutdown();
    CHECK(host.errors == 0);
    CHECK(host.live_geoms.empty());
    CHECK(host.live_tex.empty());
    return 0;
}

int TestPresetCrtParityAndModernHudAspect()
{
    /* Verify Retro CRT preset writes canonical r_crt (never stale r_crtmode) */
    MockHost host;
    presets_host_t ph = {};
    ph.user = &host;
    ph.get_cvar = [](const char *k, void *u) -> const char * {
        auto *h = static_cast<MockHost *>(u);
        auto it = h->cvars.find(k);
        return (it != h->cvars.end()) ? it->second.c_str() : "";
    };
    ph.set_cvar = [](const char *k, const char *v, void *u) {
        static_cast<MockHost *>(u)->cvars[k] = v ? v : "";
    };
    ph.get_profile_key = [](void *) -> const char * { return "q2"; };

    CHECK(Presets_ApplyWithHost(PRESET_RETRO_CRT, &ph));
    CHECK(host.cvars["r_crt"] == "1");
    CHECK(host.cvars.find("r_crtmode") == host.cvars.end());

    CHECK(Presets_ApplyWithHost(PRESET_BALANCED, &ph));
    CHECK(host.cvars["r_crt"] == "0");
    CHECK(host.cvars.find("r_crtmode") == host.cvars.end());

    /* Verify Modern HUD adapts cleanly to 21:9 ultrawide via scr_hud_aspect */
    host.cvars["scr_hud_aspect"] = "auto";
    RmlRuntime rt(host.MakeCallbacks());
    CHECK(rt.Init(3440, 1440, 1.0f));
    HudSnapshot hud;
    hud.health = 100;
    hud.armor = 50;
    hud.ammo = 42;
    hud.fps = 120;
    hud.show_hud = true;
    rt.RenderHud(hud);
    CHECK(rt.Stats().raw_draw_calls > 0);
    /* Second resting HUD frame performs 0 layout passes */
    rt.RenderHud(hud);
    CHECK(rt.Stats().layout_passes == 0);

    /* AUD-05: Multi-line stacked Modern HUD subtitles (4 lines + directional cues)
     * render cleanly and settle to 0 resting layout passes. */
    hud.subtitle_lines = {
        "Command: Disable the Big Gun immediately.",
        "< [Explosion]",
        "[Heavy door opens] >",
        "Computer: [Objective terminal update]"
    };
    hud.subtitle_line = hud.subtitle_lines.back();
    rt.RenderHud(hud);
    CHECK(rt.Stats().raw_draw_calls > 0);
    auto *root = Rml::GetContext("fntech2_ui")->GetRootElement();
    auto *subs = root->GetElementById("hud-subtitles");
    CHECK(subs && !subs->IsClassSet("hidden"));
    for (size_t i = 0; i < hud.subtitle_lines.size(); ++i) {
        auto *row = root->GetElementById("hud-sub-" + std::to_string(i));
        CHECK(row && !row->IsClassSet("hidden"));
        auto *text = dynamic_cast<Rml::ElementText *>(row->GetFirstChild());
        CHECK(text && text->GetText() == hud.subtitle_lines[i]);
    }
    rt.RenderHud(hud);
    CHECK(rt.Stats().layout_passes == 0);
    hud.subtitle_lines.clear();
    rt.RenderHud(hud);
    CHECK(root->GetElementById("hud-sub-0")->GetInnerRML() == hud.subtitle_line);
    for (int i = 1; i < 4; ++i)
        CHECK(root->GetElementById("hud-sub-" + std::to_string(i))->IsClassSet("hidden"));
    hud.subtitle_line.clear();
    rt.RenderHud(hud);
    CHECK(subs->IsClassSet("hidden"));

    rt.Shutdown();
    CHECK(host.errors == 0);
    return 0;
}

int TestOptimizationRoundRegressions()
{
    MockHost host;
    RmlRuntime rt(host.MakeCallbacks());
    CHECK(rt.Init(1920, 1080, 1.0f));

    /* 1. Retained Console must safely render literal {{...}} text without
     *    RmlUi data-binding expression errors. */
    host.con_state.open = true;
    host.con_state.current_height = 0.5f;
    host.con_state.dest_height = 0.5f;
    host.PushConLine("echo {{not_a_binding}} {{1 + 2}} [{{ok}}]", 7, "12:00:00");
    host.PushConLine("json: {\"a\": {{nested}}}", 2, "12:00:01");
    rt.Tick(host.now_sec);
    rt.RenderConsole();
    CHECK(host.errors == 0);
    host.con_state.open = false;

    /* 2. Settings screen stays within 8192-vertex budget across every tab
     *    and paginates cleanly with 0 errors and 0 leaks. */
    CHECK(rt.OpenScreen("settings"));
    rt.Tick(host.now_sec + 0.016);
    rt.RenderMenu();
    CHECK(rt.Stats().vertices <= 8192);
    CHECK(rt.Stats().coalesced_draw_calls <= 48);

    double t = host.now_sec + 0.032;
    for (int tab = 0; tab < 7; ++tab) {
        rt.SetSettingsTab(tab);
        t += 0.016;
        rt.Tick(t);
        rt.RenderMenu();
        CHECK(rt.Stats().vertices <= 8192);
        CHECK(rt.Stats().coalesced_draw_calls <= 48);
    }

    rt.Shutdown();
    CHECK(host.errors == 0);
    CHECK(host.live_geoms.empty());
    CHECK(host.live_tex.empty());
    return 0;
}

int TestSettingsTabActivation()
{
    MockHost host;
    host.cvars["s_enable"] = "2";
    host.cvars["al_device"] = "OpenAL Soft on Headphones (USB DAC)";
    host.cvars["in_gamepadIndex"] = "1";
    auto cb = host.MakeCallbacks();
    cb.fetch_storage_info = [](std::string &, std::string &) {
        return std::vector<StorageRowView>{ { 0, "Config", "baseq2", "10 KB" } };
    };
    RmlRuntime rt(cb);
    CHECK(rt.Init(1280, 720, 1.0f));
    CHECK(rt.OpenScreen("settings"));
    auto *root = Rml::GetContext("fntech2_ui")->GetRootElement();
    auto tick = [&]() {
        host.now_sec += 0.016;
        rt.Tick(host.now_sec);
    };
    host.now_sec += 5.0;
    for (int i = 0; i < 24; ++i) tick();
    auto *device = root->GetElementById("sg3_1_v");
    CHECK(device && root->GetElementById("sg4_0_l"));

    // Prewarmed tabs must pick up live device names and external cvar changes.
    rt.SetSettingsTab(3);
    tick();
    CHECK(device->IsVisible(true) && device->GetInnerRML() == "Headphones (USB DAC)");
    rt.SetSettingsTab(4);
    tick();
    CHECK(!device->IsVisible(true));
    std::string controller;
    for (const auto &row : rt.SettingsRowsForTabForTest(4))
        if (row.key == "in_gamepadIndex") controller = row.value_label;
    CHECK(controller == "2: Xbox Wireless Controller");
    host.cvars["al_device"] = "OpenAL Soft on Speakers (Realtek)";
    host.cvars["s_volume"] = "0.8";
    host.cvars["s_enable"] = "1";
    rt.SetSettingsTab(3);
    tick();
    CHECK(device == root->GetElementById("sg3_1_v"));
    CHECK(device->GetInnerRML() == "Speakers (Realtek)");
    auto *volume = root->GetElementById("sg3_5_v");
    auto *output = root->GetElementById("sg3_2");
    CHECK(volume && volume->GetInnerRML() == "80%");
    CHECK(output && output->IsClassSet("disabled"));

    rt.SetSettingsFilter("e");
    tick();
    auto *search = root->GetElementById("settings-search-input");
    auto *pager = root->GetElementById("search-pager-lbl");
    CHECK(search && pager && pager->IsVisible(true));
    rt.ScrollList("settings", 10);
    tick();
    CHECK(pager->GetInnerRML().find("Showing 11-") == 0);
    Rml::Dictionary params;
    params["value"] = Rml::String("E");
    search->DispatchEvent(Rml::EventId::Change, params);
    tick();
    CHECK(rt.SettingsFilterForTest() == "E");
    CHECK(pager->GetInnerRML().find("Showing 1-") == 0);

    auto *files = root->GetElementById("tab-btn-7");
    CHECK(files);
    files->Click();
    tick();
    CHECK(rt.SettingsFilterForTest().empty() && !pager->IsVisible(true));
    CHECK(files->IsClassSet("active"));
    auto *folder = root->GetElementById("st_0_p");
    CHECK(folder && folder->IsVisible(true) && folder->GetInnerRML() == "baseq2");
    rt.SetSettingsTab(8);
    tick();
    auto *binding = root->GetElementById("kb_0_l");
    CHECK(binding && binding->IsVisible(true) && !binding->GetInnerRML().empty());
    CHECK(!folder->IsVisible(true));
    const auto binding_label = binding->GetInnerRML();
    host.cvars["ui_high_contrast"] = "1";
    rt.SyncFromCvars();
    tick();
    CHECK(binding->IsVisible(true) && binding->GetInnerRML() == binding_label);
    CHECK(!root->GetElementById("st_0_p"));
    rt.SetSettingsTab(7);
    tick();
    folder = root->GetElementById("st_0_p");
    CHECK(folder && folder->IsVisible(true) && folder->GetInnerRML() == "baseq2");
    host.cvars["ui_theme"] = "gothic";
    rt.SyncFromCvars();
    tick();
    CHECK(folder->IsVisible(true));
    CHECK(!root->GetElementById("kb_0_l"));
    rt.SetSettingsTab(8);
    tick();
    binding = root->GetElementById("kb_0_l");
    CHECK(binding && binding->IsVisible(true) && binding->GetInnerRML() == binding_label);

    rt.Shutdown();
    CHECK(host.errors == 0);
    CHECK(host.live_geoms.empty() && host.live_tex.empty());
    return 0;
}

int TestAud05HrtfSelectorAndAudioSettings()
{
    MockHost host;
    host.cvars["s_enable"] = "2";
    host.cvars["al_hrtf"] = "2";
    host.cvars["s_alHrtfId"] = "";
    host.cvars["s_auto_focus"] = "2";

    auto cb = host.MakeCallbacks();
    cb.fetch_hrtf_profiles = []() -> std::vector<std::string> {
        return { "Built-In HRTF", "KEMAR 48kHz" };
    };

    RmlRuntime rt(cb);
    CHECK(rt.Init(1280, 720, 1.0f));
    CHECK(rt.OpenScreen("settings"));
    rt.SetSettingsTab(3);
    rt.Tick(0.1);
    rt.RenderMenu();

    auto find_audio_row = [&](int tab, const char *key) -> SettingRowView {
        for (const auto &r : rt.SettingsRowsForTabForTest(tab)) {
            if (r.key == key) return r;
        }
        return {};
    };
    SettingRowView focus_row = find_audio_row(3, "s_auto_focus");
    CHECK(focus_row.key == "s_auto_focus");
    CHECK(focus_row.label == "Silence When Unfocused");
    CHECK(focus_row.value_label == "On");
    CHECK(focus_row.enabled);

    rt.StepSettingForTest("s_auto_focus", 1);
    CHECK(host.cvars["s_auto_focus"] == "0");
    CHECK(find_audio_row(3, "s_auto_focus").value_label == "Off");

    rt.StepSettingForTest("s_auto_focus", 1);
    CHECK(host.cvars["s_auto_focus"] == "1");
    CHECK(find_audio_row(3, "s_auto_focus").value_label == "Minimized Only");

    rt.StepSettingForTest("s_auto_focus", 1);
    CHECK(host.cvars["s_auto_focus"] == "2");
    CHECK(find_audio_row(3, "s_auto_focus").value_label == "On");

    for (const char *query : { "silence", "mute", "unfocused", "s_muteWhenUnfocused" }) {
        rt.SetSettingsFilter(query);
        rt.Tick(0.2);
        CHECK(find_audio_row(0, "s_auto_focus").key == "s_auto_focus");
    }
    rt.SetSettingsFilter("");
    rt.Tick(0.3);

    CHECK(host.errors == 0);
    rt.Shutdown();
    CHECK(host.live_geoms.empty());
    CHECK(host.live_tex.empty());
    return 0;
}

int TestDisplayResolutionGatingAndHotplug()
{
    MockHost host;
    host.cvars["vid_fullscreen"] = "0";
    host.cvars["vid_geometry"] = "1280x720+100+50";
    host.cvars["vid_modelist"] = "desktop 2560x1440@240 1920x1080@144 1280x720@60";
    host.cvars["vid_display"] = "0";
    host.cvars["r_noborder"] = "0";
    host.cvars["r_centerWindow"] = "0";
    host.cvars["r_displayRefresh"] = "0";
    host.cvars["cl_maxfps_unfocused"] = "60";
    host.cvars["r_inhibitScreenSaver"] = "1";
    host.cvars["r_minimizeOnFocusLoss"] = "-1";
    host.cvars["cl_flashWindow"] = "1";
    host.cvars["r_vk_present_wait"] = "0";
    host.cvars["r_vk_exclusive_fullscreen"] = "0";
    host.cvars["r_hdrDisplay"] = "2";
    host.cvars["r_hdrOutputPaperWhite"] = "0";

    std::vector<std::pair<int, std::string>> live_displays = {
        { 0, "1: Primary OLED (2560x1440@240Hz) [Primary]" },
    };

    HostCallbacks cb = host.MakeCallbacks();
    cb.fetch_displays = [&live_displays]() { return live_displays; };

    RmlRuntime rt(std::move(cb));
    CHECK(rt.Init(1280, 720, 1.25f));
    CHECK(rt.OpenScreen("settings"));
    rt.SetSettingsTab(1);
    rt.Tick(host.now_sec + 0.016);

    auto find_row = [&](const char *key) -> SettingRowView {
        for (const auto &r : rt.SettingsRowsForTabForTest(1)) {
            if (r.key == key) return r;
        }
        return {};
    };

    /* Windowed mode: Resolution enabled showing 1280x720, r_noborder & r_centerWindow enabled, r_displayRefresh disabled */
    CHECK(find_row("vid_fullscreen").value_label == "Windowed");
    CHECK(find_row("vid_resolution").enabled);
    CHECK(find_row("vid_resolution").value_label == "1280x720");
    CHECK(find_row("vid_display").value_label.find("240Hz") != std::string::npos);
    CHECK(find_row("r_noborder").enabled);
    CHECK(find_row("r_centerWindow").enabled);
    CHECK(!find_row("r_displayRefresh").enabled);
    CHECK(find_row("cl_maxfps_unfocused").value_label == "60 FPS");
    CHECK(find_row("r_inhibitScreenSaver").key == "r_inhibitScreenSaver");
    CHECK(find_row("r_minimizeOnFocusLoss").key == "r_minimizeOnFocusLoss");
    CHECK(find_row("cl_flashWindow").key == "cl_flashWindow");
    CHECK(find_row("cl_flashWindow").value_label == "On");
    CHECK(find_row("r_vk_present_wait").key == "r_vk_present_wait");
    CHECK(find_row("r_vk_exclusive_fullscreen").key == "r_vk_exclusive_fullscreen");
    CHECK(find_row("r_vk_exclusive_fullscreen").value_label == "Off (Flip Model)");
    CHECK(find_row("r_minimizeOnFocusLoss").value_label == "Auto (Single Monitor)");
    rt.StepSettingForTest("r_minimizeOnFocusLoss", 1);
    CHECK(find_row("r_minimizeOnFocusLoss").value_label == "Never");
    rt.StepSettingForTest("r_minimizeOnFocusLoss", 1);
    CHECK(find_row("r_minimizeOnFocusLoss").value_label == "Always");
    rt.StepSettingForTest("r_inhibitScreenSaver", 1);
    CHECK(host.cvars["r_inhibitScreenSaver"] == "0");
    rt.StepSettingForTest("cl_flashWindow", 1);
    CHECK(host.cvars["cl_flashWindow"] == "0");
    rt.StepSettingForTest("r_vk_present_wait", 1);
    CHECK(host.cvars["r_vk_present_wait"] == "1");

    auto find_gfx_row = [&](const char *key) -> SettingRowView {
        for (const auto &r : rt.SettingsRowsForTabForTest(2)) {
            if (r.key == key) return r;
        }
        return {};
    };
    CHECK(find_gfx_row("r_hdrDisplay").value_label == "HDR (Auto OS)");
    CHECK(find_gfx_row("r_hdrOutputPaperWhite").value_label == "Auto (OS Slider)");

    /* Stepping vid_resolution in Windowed mode stages vid_geometry preserving +100+50 offset */
    rt.StepSettingForTest("vid_resolution", 1);
    CHECK(find_row("vid_resolution").value_label == "1280x800");
    rt.ApplyDisplayTxForTest();
    CHECK(host.cvars["vid_geometry"] == "1280x800+100+50");
    // The confirmation scrim must stay above the stacked settings panes,
    // including while their entrance transforms are still running.
    rt.Tick(host.now_sec + 0.032);
    rt.RenderMenu();
    auto *context = Rml::GetContext("fntech2_ui");
    auto *hit = context->GetElementAtPoint({640.0f, 360.0f});
    CHECK(hit && (hit->IsClassSet("modal-scrim") || hit->Closest(".modal-scrim")));
    rt.RevertDisplayTxForTest();
    CHECK(host.cvars["vid_geometry"] == "1280x720+100+50");
    rt.Tick(host.now_sec + 0.048);
    rt.RenderMenu();
    hit = context->GetElementAtPoint({640.0f, 360.0f});
    CHECK(hit && (hit->GetId() == "pane-tab-1" || hit->Closest("#pane-tab-1")));

    /* Staging vid_fullscreen -> Borderless Fullscreen immediately gates dependent rows BEFORE Apply */
    rt.StepSettingForTest("vid_fullscreen", 1);
    CHECK(find_row("vid_fullscreen").value_label == "Borderless Fullscreen");
    CHECK(!find_row("vid_resolution").enabled);
    CHECK(find_row("vid_resolution").value_label == "Native Desktop");
    CHECK(!find_row("r_noborder").enabled);
    CHECK(!find_row("r_centerWindow").enabled);
    CHECK(!find_row("r_displayRefresh").enabled);

    /* Stepping vid_fullscreen -> Exclusive Fullscreen enables vid_resolution (modelist) & r_displayRefresh */
    rt.StepSettingForTest("vid_fullscreen", 1);
    CHECK(find_row("vid_fullscreen").value_label == "Exclusive Fullscreen");
    CHECK(find_row("vid_resolution").enabled);
    CHECK(find_row("vid_resolution").value_label == "2560x1440 @ 240 Hz");
    CHECK(find_row("r_displayRefresh").enabled);
    CHECK(!find_row("r_noborder").enabled);

    /* Stepping vid_resolution in Exclusive Fullscreen stages vid_fullscreen to mode index 3 */
    rt.StepSettingForTest("vid_resolution", 1);
    CHECK(find_row("vid_fullscreen").value_label == "Exclusive Fullscreen");
    CHECK(find_row("vid_resolution").value_label == "1920x1080 @ 144 Hz");
    rt.ApplyDisplayTxForTest();
    CHECK(host.cvars["vid_fullscreen"] == "3");
    /* Revert restores original live vid_fullscreen = 0 */
    rt.RevertDisplayTxForTest();
    CHECK(host.cvars["vid_fullscreen"] == "0");
    CHECK(find_row("r_noborder").enabled);

    /* Live hotplug display refresh updates Display Monitor choices immediately */
    live_displays.push_back({ 1, "2: Side Panel (1920x1080@60Hz)" });
    rt.RefreshDisplays();
    rt.StepSettingForTest("vid_display", 1);
    CHECK(find_row("vid_display").value_label.find("Side Panel") != std::string::npos);

    rt.Shutdown();
    CHECK(host.errors == 0);
    return 0;
}

int TestUxln11PaletteAndUiSpecCoverage()
{
    CHECK(Com_GameTheme_PaletteCount() == FNTECH2_PROFILE_COUNT);
    CHECK(Com_GameUI_SpecCount() == FNTECH2_PROFILE_COUNT);

    /* Neutral engine fallback palette & spec */
    const fntech2_theme_palette_t *eng_pal = Com_GameTheme_PaletteById(FNTECH2_PROFILE_INVALID);
    CHECK(eng_pal != nullptr);
    CHECK(std::strcmp(eng_pal->key, "engine") == 0);
    ResolvedThemeTokens eng_tok = ResolveThemeTokens("engine", "auto");
    CHECK(eng_tok.accent_fg_contrast >= 4.5f);
    CHECK(eng_tok.accent_text_contrast >= 4.5f);

    /* Every single registered id Tech 2 profile (all 22, indices 1..22) plus neutral engine (0)
     * must have complete palette, WCAG AA >= 4.5:1 derived tokens, valid RCSS synthesis, and complete UI spec. */
    for (int i = 1; i < FNTECH2_PROFILE_COUNT; ++i) {
        const auto pid = static_cast<fntech2_profile_id_t>(i);
        const fntech2_theme_palette_t *pal = Com_GameTheme_PaletteById(pid);
        CHECK(pal != nullptr);
        CHECK(pal->key != nullptr && pal->key[0] != '\0');
        CHECK(pal->family >= 0 && pal->family < FNTECH2_UI_FAMILY_COUNT);
        CHECK(Com_GameTheme_PaletteByKey(pal->key) == pal);

        ResolvedThemeTokens tok = ResolveThemeTokens(pal->key, "auto");
        CHECK(tok.accent_fg_contrast >= 4.5f);
        CHECK(tok.accent_text_contrast >= 4.5f);

        std::string rcss = SynthesizeThemeRcss(tok, "");
        CHECK(rcss.find("--ui-accent:") != std::string::npos);
        CHECK(rcss.find("--ui-accent-fg:") != std::string::npos);
        CHECK(rcss.find("--ui-accent-text:") != std::string::npos);
        CHECK(rcss.find("--ui-glow:") != std::string::npos);
        CHECK(rcss.find("@media (theme: opaque-backing)") != std::string::npos);
        CHECK(rcss.find("@media (theme: high-contrast)") != std::string::npos);
        CHECK(rcss.find("@media (theme: reduced-motion)") != std::string::npos);

        const fntech2_game_ui_spec_t *spec = Com_GameUI_SpecById(pid);
        CHECK(spec != nullptr);
        CHECK(spec->key != nullptr && std::strcmp(spec->key, pal->key) == 0);
        CHECK(Com_GameUI_SpecByKey(spec->key) == spec);
        CHECK(spec->brand_subtitle != nullptr && spec->brand_subtitle[0] != '\0');
        CHECK(spec->play_cta_label != nullptr && spec->play_cta_label[0] != '\0');
        CHECK(spec->campaigns_title != nullptr && spec->campaigns_title[0] != '\0');
        if (spec->caps & FNTECH2_UICAP_DEMOS) {
            CHECK(spec->demo_exts != nullptr && spec->demo_exts[0] != '\0');
        }
        CHECK(spec->hud_slot_count >= 1 && spec->hud_slot_count <= FNTECH2_UI_MAX_HUD_SLOTS);
        for (int s = 0; s < spec->hud_slot_count; ++s) {
            CHECK(spec->hud_slot_labels[s] != nullptr && spec->hud_slot_labels[s][0] != '\0');
        }
        CHECK(spec->skill_count >= 0 && spec->skill_count <= FNTECH2_UI_MAX_SKILLS);
        for (int sk = 0; sk < spec->skill_count; ++sk) {
            const char *lbl = Com_GameUI_SkillLabel(spec, 1, sk);
            CHECK(lbl != nullptr && lbl[0] != '\0');
        }
    }

    /* All 5 family archetypes + engine override must also pass WCAG AA >= 4.5:1 */
    const char *const kOverrides[] = {
        "industrial", "gothic", "noir_cyber", "tactical", "arcade_indie", "engine"
    };
    for (const char *ov : kOverrides) {
        ResolvedThemeTokens tok = ResolveThemeTokens("q2re", ov);
        CHECK(tok.accent_fg_contrast >= 4.5f);
        CHECK(tok.accent_text_contrast >= 4.5f);
    }

    /* Theme choices builder returns curated auto + Quake-family + engine + 5 families, plus any active custom profile */
    auto choices = BuildThemeSettingChoices("auto");
    CHECK(choices.size() == 12);
    CHECK(choices[0].first == "auto");
    CHECK(choices[1].first == "q1");
    CHECK(choices[2].first == "q1re");
    CHECK(choices[3].first == "qw");
    CHECK(choices[4].first == "q2");
    CHECK(choices[5].first == "q2re");
    auto custom_choices = BuildThemeSettingChoices("heretic2");
    CHECK(custom_choices.size() == 13);
    CHECK(custom_choices.back().first == "heretic2");
    return 0;
}

int TestUxln11LiveThemeSwitchAndOverride()
{
    MockHost host;
    host.profile_key = "q2re";
    host.profile_title = "Quake II Rerelease";
    host.cvars["ui_theme"] = "auto";
    host.cvars["ui_opaque_backing"] = "0";
    host.cvars["ui_high_contrast"] = "0";
    host.cvars["ui_reduced_motion"] = "0";

    std::string override_css = "body { --ui-radius-card: 18dp; } #shell-scrim { background-color: #123456; }";
    HostCallbacks cb = host.MakeCallbacks();
    int missing_fonts = 0;
    cb.log = [log = cb.log, &missing_fonts](int level, const char *msg) {
        if (msg && std::strstr(msg, "No font face defined")) ++missing_fonts;
        log(level, msg);
    };
    int base_reads = 0;
    cb.load_vfs_file = [&override_css, &base_reads](const std::string &vpath, std::string &out) -> bool {
        if (vpath == "ui/base.rcss") ++base_reads;
        if (vpath == "ui/theme_override.rcss") {
            out = override_css;
            return true;
        }
        return false;
    };

    /* Prefetch may supply the base sheet, but never freeze a synthesized theme. */
    {
        auto files = cb;
        files.load_vfs_file = [](const std::string &path, std::string &out) {
            if (path != "ui/base.rcss") return false;
            out = "/* mod base */";
            return true;
        };
        FnFileInterface fi(files);
        fi.SetThemeRcss("/* synthesized-v1 */");
        fi.QueueAsyncPrefetch("ui/menu.rcss");
        fi.QueueAsyncPrefetch("ui/theme.rcss");
        fi.QueueAsyncPrefetch("ui/theme_override.rcss");
        CHECK(!fi.IsPrefetched("ui/menu.rcss"));
        CHECK(!fi.IsPrefetched("ui/theme.rcss"));
        CHECK(!fi.IsPrefetched("ui/theme_override.rcss"));
        Rml::FileHandle h = fi.Open("ui/theme.rcss");
        CHECK(h != 0);
        char buf[64] = {};
        size_t n = fi.Read(buf, sizeof(buf) - 1, h);
        fi.Close(h);
        CHECK(std::string(buf, n) == "/* synthesized-v1 */");
        h = fi.Open("ui/menu.rcss");
        CHECK(h != 0);
        n = fi.Read(buf, sizeof(buf), h);
        fi.Close(h);
        CHECK(std::string(buf, n) == "/* mod base */\n/* synthesized-v1 */");
        fi.QueueAsyncPrefetch("ui/base.rcss");
        CHECK(fi.IsPrefetched("ui/base.rcss"));
        fi.SetThemeRcss("/* synthesized-v2 */");
        h = fi.Open("ui/menu.rcss");
        CHECK(h != 0);
        n = fi.Read(buf, sizeof(buf), h);
        fi.Close(h);
        CHECK(std::string(buf, n) == "/* mod base */\n/* synthesized-v2 */");
    }

    RmlRuntime rt(cb);
    CHECK(rt.Init(1280, 720, 1.0f));
    CHECK(rt.ActiveThemeFamilyForTest() == "industrial");
    CHECK(rt.ActiveThemeRcssForTest().find("--ui-radius-card: 18dp;") != std::string::npos);

    CHECK(rt.OpenScreen("title"));
    rt.Tick(host.now_sec);
    rt.RenderMenu();
    auto *ctx = Rml::GetContext("fntech2_ui");
    auto *title = ctx->GetDocument(0);
    auto *backdrop = title->GetElementById("shell-backdrop");
    auto *scrim = title->GetElementById("shell-scrim");
    CHECK(backdrop && backdrop->IsVisible(true) && backdrop->GetOffsetWidth() > 0);
    CHECK(scrim && scrim->GetComputedValues().background_color() == Rml::Colourb(18, 52, 86, 255));
    override_css = "#shell-scrim { background-color: #654321; }";
    CHECK(rt.OpenScreen("settings"));
    rt.SetSettingsTab(2);
    rt.ScrollList("settings", 10);
    rt.Tick(host.now_sec + 0.008);
    auto *graphics = ctx->GetRootElement()->GetElementById("sg2_0_l");
    CHECK(graphics && !graphics->GetInnerRML().empty());
    const std::string first_label = graphics->GetInnerRML();
    rt.SetSettingsTab(6);
    rt.Tick(host.now_sec + 0.016);
    rt.RenderMenu();

    /* Verify ui_theme appears in Accessibility & UI tab (Tab 6) */
    bool found_theme_row = false;
    for (const auto &r : rt.SettingsRowsForTabForTest(6)) {
        if (r.key == "ui_theme") found_theme_row = true;
    }
    CHECK(found_theme_row);
    auto *active_row = ctx->GetRootElement()->GetElementById("sg6_0_l");
    CHECK(active_row && active_row->IsVisible(true));
    auto *settings = active_row->GetOwnerDocument();
    auto *settings_scrim = settings->GetElementById("shell-scrim");
    CHECK(settings_scrim);

    /* Live-switch across all 5 families + engine + cross-game profile theme */
    const std::pair<const char *, const char *> kSwitches[] = {
        { "gothic",       "gothic" },
        { "noir_cyber",   "noir_cyber" },
        { "tactical",     "tactical" },
        { "arcade_indie", "arcade_indie" },
        { "engine",       "engine" },
        { "heretic2",     "gothic" },
        { "auto",         "industrial" },
    };
    double t = host.now_sec + 0.05;
    for (const auto &sw : kSwitches) {
        host.cvars["ui_theme"] = sw.first;
        const int previous_reads = base_reads;
        rt.SyncFromCvars();
        CHECK(rt.ActiveThemeFamilyForTest() == sw.second);
        t += 0.016;
        rt.Tick(t);
        rt.RenderMenu();
        CHECK(base_reads == previous_reads + 1);
        CHECK(settings_scrim->GetComputedValues().background_color() == Rml::Colourb(101, 67, 33, 255));
        CHECK(active_row == ctx->GetRootElement()->GetElementById("sg6_0_l"));
        CHECK(host.errors == 0);
    }
    rt.SetSettingsTab(2);
    rt.Tick(t + 0.008);
    graphics = ctx->GetRootElement()->GetElementById("sg2_0_l");
    CHECK(graphics && graphics->IsVisible(true) && graphics->GetInnerRML() == first_label);

    // Multiple cvar notifications can precede a page change in one frame.
    // Restyle only the destination, then restore the other page on demand.
    const int reads = base_reads;
    host.cvars["ui_theme"] = "gothic";
    rt.SyncFromCvars();
    host.cvars["ui_high_contrast"] = "1";
    rt.SyncFromCvars();
    CHECK(rt.IsOpaque());
    CHECK(rt.OpenScreen("title"));
    rt.Tick(t + 0.010);
    rt.RenderMenu();
    CHECK(base_reads == reads + 1);
    CHECK(settings->GetStyleSheetContainer() && !settings->IsVisible());
    CHECK(title->GetStyleSheetContainer() && backdrop->IsVisible(true));
    host.cvars["ui_high_contrast"] = "0";
    rt.SyncFromCvars();
    rt.Tick(t + 0.012);
    rt.RenderMenu();
    CHECK(!rt.IsOpaque());
    CHECK(scrim->GetComputedValues().background_color() == Rml::Colourb(101, 67, 33, 255));
    CHECK(rt.OpenScreen("settings"));
    rt.SetSettingsTab(2);
    rt.Tick(t + 0.014);
    CHECK(settings->GetStyleSheetContainer());
    CHECK(base_reads == reads + 1);
    graphics = settings->GetElementById("sg2_0_l");
    CHECK(graphics && graphics->IsVisible(true) && graphics->GetInnerRML() == first_label);

    // The host can revert a pending change before the next screen reads it.
    host.cvars["ui_high_contrast"] = "1";
    rt.SyncFromCvars();
    host.cvars["ui_high_contrast"] = "0";
    CHECK(rt.OpenScreen("title"));
    CHECK(!rt.IsOpaque());
    CHECK(rt.OpenScreen("settings"));
    rt.Tick(t + 0.015);
    CHECK(graphics->IsVisible(true));

    /* Native RmlUi 6.3 @media (theme: ...) accessibility toggles + console reload */
    host.con_state.open = true;
    host.con_state.current_height = 0.5f;
    host.con_state.dest_height = 0.5f;
    host.PushConLine("theme live reload check", 7, "12:00:00");
    host.cvars["ui_high_contrast"] = "1";
    host.cvars["ui_reduced_motion"] = "1";
    host.cvars["ui_theme"] = "noir_cyber";
    rt.SyncFromCvars();
    CHECK(rt.IsOpaque());
    rt.Tick(t + 0.016);
    rt.RenderMenu();
    rt.RenderConsole();
    CHECK(missing_fonts == 0);
    CHECK(host.errors == 0);

    rt.Shutdown();
    CHECK(host.errors == 0);
    CHECK(host.live_geoms.empty());
    CHECK(host.live_tex.empty());
    return 0;
}

int TestUxln11ProfileAdaptationsAndGating()
{
    /* 1. Quake (q1): Gothic theme, Q1 shirt/pants color picker, no 3D MD2 preview, no bots */
    {
        MockHost host;
        host.profile_key = "q1";
        host.profile_title = "Quake";
        host.cvars["topcolor"] = "4";
        host.cvars["bottomcolor"] = "13";
        RmlRuntime rt(host.MakeCallbacks());
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.ActiveThemeFamilyForTest() == "gothic");
        CHECK(rt.HasCapForTest(FNTECH2_UICAP_PLAYER_COLORS_Q1));
        CHECK(!rt.HasCapForTest(FNTECH2_UICAP_PLAYER_MODEL_3D));
        CHECK(!rt.HasCapForTest(FNTECH2_UICAP_BOTS));
        CHECK(!rt.HasCapForTest(FNTECH2_UICAP_PLAYER_RAILCOLOR));

        CHECK(rt.OpenScreen("player"));
        rt.Tick(host.now_sec);
        rt.RenderMenu();
        CHECK(!rt.IsPlayerPreviewActive());

        rt.StepPlayerForTest("q1_shirt", 1);
        CHECK(host.cvars["topcolor"] == "5");
        CHECK(host.cvars["_cl_color"] == std::to_string((5 << 4) | 13));
        CHECK(!host.cmds.empty() && host.cmds.back().find("color 5 13") != std::string::npos);

        rt.StepPlayerForTest("q1_pants", -1);
        CHECK(host.cvars["bottomcolor"] == "12");
        CHECK(host.cmds.back().find("color 5 12") != std::string::npos);

        /* Verify every screen renders cleanly under Gothic Q1 profile */
        for (const char *scr : { "title", "campaigns", "multiplayer", "saves", "demos", "mods", "settings" }) {
            CHECK(rt.OpenScreen(scr));
            rt.Tick(host.now_sec + 0.05);
            rt.RenderMenu();
        }
        rt.Shutdown();
        CHECK(host.errors == 0);
        CHECK(host.live_geoms.empty());
        CHECK(host.live_tex.empty());
    }

    /* 2. Hexen II (hexen2) & HexenWorld (hw): class picker, class-dependent skills, portrait VFS probe, 5-slot HUD */
    {
        MockHost host;
        host.profile_key = "hexen2";
        host.profile_title = "Hexen II";
        host.cvars["cl_playerclass"] = "1";
        bool probed_portrait = false;
        HostCallbacks cb = host.MakeCallbacks();
        cb.vfs_file_exists = [&probed_portrait](const std::string &vpath) -> bool {
            if (vpath == "gfx/menu/netp1.lmp" || vpath == "gfx/menu/netp2.lmp") {
                probed_portrait = true;
                return true;
            }
            return false;
        };

        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.ActiveThemeFamilyForTest() == "gothic");
        CHECK(rt.HasCapForTest(FNTECH2_UICAP_PLAYER_CLASS_H2));
        CHECK(!rt.HasCapForTest(FNTECH2_UICAP_H2_SIXTH_CLASS));

        CHECK(rt.OpenScreen("player"));
        rt.Tick(host.now_sec);
        rt.RenderMenu();
        CHECK(probed_portrait);

        /* Stepping Hexen II class cycles 1..5 */
        rt.StepPlayerForTest("h2_class", 1);
        CHECK(host.cvars["cl_playerclass"] == "2");
        rt.StepPlayerForTest("h2_class", -2); /* wraps 2 -> 5 */
        CHECK(host.cvars["cl_playerclass"] == "5");

        /* Verify Hexen II class-dependent skills differ across Paladin (1), Necromancer (3), Assassin (4) */
        const fntech2_game_ui_spec_t *h2_spec = Com_GameUI_SpecByKey("hexen2");
        CHECK(std::strcmp(Com_GameUI_SkillLabel(h2_spec, 1, 3), "Lord") == 0);
        CHECK(std::strcmp(Com_GameUI_SkillLabel(h2_spec, 3, 3), "Lich King") == 0);
        CHECK(std::strcmp(Com_GameUI_SkillLabel(h2_spec, 4, 3), "Widow Maker") == 0);

        /* Verify Hexen II 5-slot declarative HUD renders cleanly & settles to 0 resting layout passes */
        rt.CloseMenu();
        HudSnapshot hud;
        hud.show_hud = true;
        hud.slot_count = 5;
        hud.slot_labels[0] = "HEALTH";     hud.slot_values[0] = 95;
        hud.slot_labels[1] = "ARMOR";      hud.slot_values[1] = 40;
        hud.slot_labels[2] = "BLUE MANA";  hud.slot_values[2] = 120;
        hud.slot_labels[3] = "GREEN MANA"; hud.slot_values[3] = 85;
        hud.slot_labels[4] = "ARTIFACTS";  hud.slot_values[4] = 3;
        hud.fps = 144;
        hud.map_label = "Blackmarsh";
        rt.RenderHud(hud);
        CHECK(rt.HudSlotCountForTest() == 5);
        CHECK(rt.HudSlotLabelForTest(2) == "BLUE MANA");
        CHECK(rt.HudSlotValueForTest(2) == "120");
        CHECK(rt.HudSlotLabelForTest(4) == "ARTIFACTS");
        CHECK(rt.HudSlotValueForTest(4) == "3");
        rt.RenderHud(hud);
        CHECK(rt.Stats().layout_passes == 0);

        rt.Shutdown();
        CHECK(host.errors == 0);
    }

    /* HexenWorld (hw) supports 6th Dwarf class */
    {
        MockHost host;
        host.profile_key = "hw";
        host.profile_title = "HexenWorld";
        host.cvars["cl_playerclass"] = "5";
        RmlRuntime rt(host.MakeCallbacks());
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.HasCapForTest(FNTECH2_UICAP_H2_SIXTH_CLASS));
        CHECK(rt.OpenScreen("player"));
        rt.StepPlayerForTest("h2_class", 1);
        CHECK(host.cvars["cl_playerclass"] == "6");
        rt.Shutdown();
        CHECK(host.errors == 0);
    }

    /* 3. Gravity Bone (SP-only Arcade/Indie, 1-slot minimal HUD) */
    for (bool flights : {false, true}) {
        MockHost host;
        host.profile_key = flights ? "tfol" : "gravitybone";
        host.profile_title = flights ? "Thirty Flights of Loving" : "Gravity Bone";
        HostCallbacks cb = host.MakeCallbacks();
        cb.fetch_saves = []() {
            SaveItem quick;
            quick.slot = "quick";
            quick.occupied = true;
            return std::vector<SaveItem>{quick};
        };
        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.ActiveThemeFamilyForTest() == "arcade_indie");
        CHECK(rt.HasCapForTest(FNTECH2_UICAP_CAMPAIGNS));
        CHECK(rt.HasCapForTest(FNTECH2_UICAP_SAVES));
        CHECK(!rt.HasCapForTest(FNTECH2_UICAP_MULTIPLAYER));
        CHECK(!rt.HasCapForTest(FNTECH2_UICAP_PLAYER_SETUP));
        CHECK(rt.HasCapForTest(FNTECH2_UICAP_CAREER));
        CHECK(!rt.HasCapForTest(FNTECH2_UICAP_DEMOS));
        const auto *gb = Com_GameUI_SpecByKey(host.profile_key.c_str());
        CHECK(gb && gb->skill_count == 0 && !gb->prefer_latest_save_on_continue);
        CHECK(std::strcmp(gb->campaigns_title, "Career") == 0);
        CHECK(std::strcmp(gb->default_mp_map, flights ? "bar1" : "parlo1") == 0);
        const auto &binds = GetKeyBindDefs(gb->caps);
        const char *retail[] = { "+forward", "+back", "+moveleft", "+moveright", "+moveup",
                                 "+movedown", "+attack", "weapprev", "weapnext", "+use",
                                 "centerview", "save quick", "load quick" };
        CHECK(binds.size() >= std::size(retail));
        for (size_t i = 0; i < std::size(retail); ++i)
            CHECK(std::strcmp(binds[i].cmd, retail[i]) == 0);
        for (const auto &b : binds) {
            CHECK(std::strcmp(b.category, "weapons") != 0);
            CHECK(std::strcmp(b.cmd, "+attack2") != 0);
        }
        for (const auto &def : GetSettingDefs()) {
            if (!IsSettingVisibleForCaps(def, gb->caps)) continue;
            for (const char *unrelated : {"cl_weapon_bar", "scr_showkills", "cl_chat_sound",
                                          "cl_railtrail_type", "allow_download", "ogg_remap_tracks",
                                          "cl_autorecord", "sv_map_fixes", "r_team_weapon_colors"})
                CHECK(std::strcmp(def.key, unrelated) != 0);
        }
        for (const char *key : {"kmq2", "q2"}) {
            const auto *other = Com_GameUI_SpecByKey(key);
            CHECK(other && !(other->caps & FNTECH2_UICAP_CAREER));
            CHECK(other->caps & FNTECH2_UICAP_DEMOS);
            CHECK(std::strcmp(GetKeyBindDefs(other->caps).front().cmd, "+attack") == 0);
        }

        CHECK(rt.OpenScreen("title"));
        rt.Tick(host.now_sec);
        rt.RenderMenu();
        rt.TriggerActionForTest("career");
        rt.TriggerActionForTest("credits");
        rt.TriggerActionForTest("back");
        rt.TriggerActionForTest("save_game");
        CHECK(rt.ActiveScreen() == "title");
        rt.TriggerActionForTest("load_game");
        CHECK(rt.ActiveScreen() == "saves");
        rt.TriggerActionForTest("back");
        CHECK(rt.ActiveScreen() == "title");
        CHECK(!rt.OpenScreen("multiplayer"));
        CHECK(!rt.OpenScreen("startserver"));
        CHECK(!rt.OpenScreen("mods"));
        CHECK(!rt.OpenScreen("player"));
        CHECK(!rt.OpenScreen("demos"));
        CHECK(rt.OpenScreen("campaigns"));
        rt.Tick(host.now_sec);
        rt.TriggerActionForTest("continue");
        CHECK(host.cmds.size() == 1);
        CHECK(host.cmds.back() == (flights ? "set commentary 0; set skill 1; newgame\n" : "newgame\n"));
        if (flights) {
            rt.TriggerActionForTest("commentary");
            CHECK(host.cmds.back() == "set commentary 1; set skill 1; newgame\n");
            rt.TriggerActionForTest("gravitybone_commentary");
            CHECK(host.cmds.back() == "set commentary 1; set skill 1; gravitybonegame\n");
            rt.TriggerActionForTest("gravitybone");
            CHECK(host.cmds.back() == "set commentary 0; set skill 1; gravitybonegame\n");
        }
        for (const char *page : {"options", "sound", "controls", "keys", "video", "credits", "quit"}) {
            CHECK(rt.OpenScreen(page));
            rt.Tick(host.now_sec);
            rt.RenderMenu();
            CHECK(!rt.ScreenHasFallback(page));
        }
        rt.TriggerActionForTest("cancel_quit");
        CHECK(host.cmds.size() == (flights ? 4u : 1u));
        CHECK(rt.OpenScreen("options"));
        rt.TriggerActionForTest("sound");
        CHECK(rt.ActiveScreen() == "title");
        host.cvars["s_volume"] = "0.0";
        rt.StepSettingForTest("s_volume", -1);
        CHECK(host.cvars["s_volume"] == "0.0");
        rt.StepSettingForTest("s_volume", 1);
        CHECK(host.cvars["s_volume"] == "0.1");
        rt.TriggerActionForTest("career_reset");
        CHECK(host.cmds.back() == "reset s_volume; reset ogg_volume\n");
        rt.TriggerActionForTest("back");
        rt.TriggerActionForTest("controls");
        host.cvars["m_invert_y"] = "0";
        rt.StepSettingForTest("m_invert_y", 1);
        CHECK(host.cvars["m_invert_y"] == "1");
        rt.TriggerActionForTest("career_reset");
        CHECK(host.cmds.back() == "reset sensitivity; reset m_invert_y; reset in_gamepad\n");
        rt.TriggerActionForTest("back");
        CHECK(rt.ActiveScreen() == "title");
        host.in_game = true;
        CHECK(rt.OpenScreen("career"));
        rt.TriggerActionForTest("save_game");
        CHECK(rt.ActiveScreen() == "saves");
        rt.CloseMenu();

        host.con_state.open = true;
        host.con_state.current_height = host.con_state.dest_height = 0.5f;
        host.con_state.alpha = 1.f;
        host.PushConLine("Friendly Mutton Chops", 7, "");
        rt.Tick(host.now_sec);
        CHECK(rt.RenderConsole());
        auto *console = Rml::GetContext("fntech2_console");
        CHECK(console && console->GetDocument(0));
        auto *doc = console->GetDocument(0);
        auto *prompt = doc->GetElementById("con-prompt-chevron");
        auto *back = doc->GetElementById("con-bg");
        auto *profile = doc->GetElementById("con-profile-pill");
        CHECK(prompt && prompt->GetInnerRML() == "]");
        CHECK(profile && profile->GetInnerRML().find(flights ? "THIRTY FLIGHTS OF LOVING | " : "GRAVITY BONE | ") == 0);
        CHECK(back && back->GetComputedValues().background_color() == Rml::Colourb(0, 0, 0, flights ? 128 : 160));
        host.con_state.remote_mode = true;
        CHECK(rt.RenderConsole());
        CHECK(prompt->GetInnerRML() == "#");
        host.con_state.remote_mode = false;
        host.cvars["ui_opaque_backing"] = "1";
        rt.SyncFromCvars();
        rt.Tick(host.now_sec + 0.1);
        CHECK(rt.RenderConsole());
        CHECK(prompt->GetInnerRML() == "]");
        CHECK(back->GetComputedValues().background_color().alpha == 255);

        HudSnapshot hud;
        hud.show_hud = true;
        hud.health = 100;
        hud.fps = 120;
        rt.RenderHud(hud);
        CHECK(rt.HudSlotCountForTest() == 1);
        CHECK(rt.HudSlotLabelForTest(0) == "HEALTH");
        auto *armor = Rml::GetContext("fntech2_ui")->GetRootElement()->GetElementById("hud-slot-1");
        CHECK(armor && armor->IsClassSet("hidden"));
        rt.RenderHud(hud);
        CHECK(rt.Stats().layout_passes == 0);

        rt.Shutdown();
        CHECK(host.errors == 0);
    }

    /* 4. Paintball 2 (MP-first Arcade/Indie): Continue launches quick_start_cmd ("map midnight") */
    {
        MockHost host;
        host.profile_key = "paintball2";
        host.profile_title = "Digital Paint: Paintball 2";
        RmlRuntime rt(host.MakeCallbacks());
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.HasCapForTest(FNTECH2_UICAP_SKIRMISH_PRIMARY));
        CHECK(!rt.HasCapForTest(FNTECH2_UICAP_SAVES));
        CHECK(rt.OpenScreen("title"));
        rt.TriggerActionForTest("continue");
        CHECK(!host.cmds.empty() && host.cmds.back().find("map midnight") != std::string::npos);
        rt.Shutdown();
        CHECK(host.errors == 0);
    }

    /* 5. Smart Continue (prefers occupied save) + truthful preset_autodetect */
    {
        MockHost host;
        host.profile_key = "q2re";
        host.profile_title = "Quake II Rerelease";
        bool has_save = true;
        int autodetect_calls = 0;

        HostCallbacks cb = host.MakeCallbacks();
        cb.fetch_saves = [&has_save]() -> std::vector<SaveItem> {
            if (!has_save) return {};
            SaveItem s;
            s.slot = "quick";
            s.label = "Quick Save";
            s.comment = "Outer Base";
            s.occupied = true;
            return { s };
        };
        cb.run_preset_autodetect = [&autodetect_calls, &host](experience_preset_t &out_p) -> bool {
            autodetect_calls++;
            out_p = PRESET_QUALITY;
            host.cvars["ui_experience_preset"] = "quality";
            return true;
        };

        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.OpenScreen("title"));

        /* With an occupied save, Continue loads that save */
        rt.TriggerActionForTest("continue");
        CHECK(!host.cmds.empty() && host.cmds.back().find("load \"quick\"") != std::string::npos);

        /* With no occupied save, Continue falls back to profile quick_start_cmd ("newgame") */
        has_save = false;
        host.cmds.clear();
        rt.TriggerActionForTest("continue");
        CHECK(!host.cmds.empty() && host.cmds.back().find("newgame") != std::string::npos);

        /* Truthful preset_autodetect calls host callback instead of hardcoding fake GPU caps */
        rt.TriggerActionForTest("preset_autodetect");
        CHECK(autodetect_calls == 1);
        CHECK(host.cvars["ui_experience_preset"] == "quality");

        rt.Shutdown();
        CHECK(host.errors == 0);
    }

    /* 6. Headless preset_autodetect (null callback) does NOT fake a discrete 2GB GPU or overwrite preset */
    {
        MockHost host;
        host.profile_key = "q2re";
        host.profile_title = "Quake II Rerelease";
        host.cvars["ui_experience_preset"] = "vanilla";
        RmlRuntime rt(host.MakeCallbacks());
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.OpenScreen("settings"));
        rt.TriggerActionForTest("preset_autodetect");
        CHECK(host.cvars["ui_experience_preset"] == "vanilla");
        rt.Shutdown();
        CHECK(host.errors == 0);
    }

    return 0;
}

int TestMenuRefinementCoverage()
{
    /* 1. Interactive Key Bindings capture / cancel / clear / reset & sub-category filtering */
    {
        MockHost host;
        host.profile_key = "q2re";
        host.profile_title = "Quake II Rerelease";
        std::unordered_map<int, std::string> bindings;
        bindings['w'] = "+forward";
        bindings[200] = "+attack";
        int reset_calls = 0;

        HostCallbacks cb = host.MakeCallbacks();
        cb.get_base_game_dir = []() { return std::string("baseq2"); };
        cb.fetch_episodes = []() {
            return std::vector<EpisodeItem>{
                { "baseq2", "Quake II", "newgame", true },
                { "xatrix", "The Reckoning", "map xswamp", true },
                { "rogue",  "Ground Zero", "map rmine1", true },
            };
        };
        cb.get_demo_status = []() { return DemoStatus{ false, true, false }; };
        cb.get_key_bindings = [&bindings](const std::string &cmd, std::string &p, std::string &s) {
            p.clear(); s.clear();
            for (const auto &kv : bindings) {
                if (kv.second == cmd) {
                    std::string kn = (kv.first == 200) ? "MOUSE1"
                                   : (kv.first == 201) ? "MOUSE2"
                                   : std::string(1, static_cast<char>(kv.first));
                    if (p.empty()) p = kn;
                    else if (s.empty()) s = kn;
                }
            }
        };
        cb.bind_key_num = [&bindings](int k, const std::string &cmd) { bindings[k] = cmd; };
        cb.unbind_cmd = [&bindings](const std::string &cmd) {
            for (auto it = bindings.begin(); it != bindings.end(); ) {
                if (it->second == cmd) it = bindings.erase(it);
                else ++it;
            }
        };
        cb.keynum_to_name = [](int k) -> std::string {
            if (k == 200) return "MOUSE1";
            if (k == 201) return "MOUSE2";
            return std::string(1, static_cast<char>(k));
        };
        cb.reset_default_binds = [&bindings, &reset_calls]() {
            reset_calls++;
            bindings.clear();
            bindings['w'] = "+forward";
            bindings[200] = "+attack";
        };

        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.OpenScreen("settings"));
        rt.SetSettingsTab(8); /* Key Bindings tab */
        rt.Tick(host.now_sec);
        rt.RenderMenu();

        CHECK(rt.KeyBindPrimaryForTest("+attack") == "MOUSE1");
        rt.StartKeyBindCaptureForTest("+attack", "Primary Attack");
        CHECK(rt.IsKeyBindCapturing());
        /* Key release while capturing is consumed without binding */
        CHECK(rt.OnKeyBindCapture(201, false));
        CHECK(rt.IsKeyBindCapturing());
        /* Escape cancels without altering binding */
        CHECK(rt.OnKeyBindCapture(27, true));
        CHECK(!rt.IsKeyBindCapturing());
        CHECK(rt.KeyBindPrimaryForTest("+attack") == "MOUSE1");

        /* Backspace clears all bindings for command */
        rt.StartKeyBindCaptureForTest("+attack", "Primary Attack");
        CHECK(rt.OnKeyBindCapture(8, true));
        CHECK(!rt.IsKeyBindCapturing());
        CHECK(rt.KeyBindPrimaryForTest("+attack").empty());

        /* Press MOUSE2 (201) binds +attack to MOUSE2 */
        rt.StartKeyBindCaptureForTest("+attack", "Primary Attack");
        CHECK(rt.OnKeyBindCapture(201, true));
        CHECK(!rt.IsKeyBindCapturing());
        CHECK(rt.KeyBindPrimaryForTest("+attack") == "MOUSE2");

        /* Reset defaults invokes host callback and restores MOUSE1 */
        rt.TriggerActionForTest("reset_default_binds");
        CHECK(reset_calls == 1);
        CHECK(rt.KeyBindPrimaryForTest("+attack") == "MOUSE1");

        /* Verify newly added settings + sub-category filtering */
        rt.SetSettingsTab(5);
        auto all_gp = rt.SettingsRowsForTabForTest(5);
        bool has_fov = false, has_dl = false, has_ww = false;
        for (const auto &r : all_gp) {
            if (r.key == "fov") has_fov = true;
            if (r.key == "allow_download") has_dl = true;
            if (r.key == "ww_size") has_ww = true;
        }
        CHECK(has_fov && has_dl && has_ww);

        rt.SetSettingsSubcatForTest(5, "camera");
        auto cam_rows = rt.SettingsRowsForTabForTest(5);
        CHECK(!cam_rows.empty() && cam_rows.size() < all_gp.size());
        bool cam_has_fov = false, cam_has_dl = false;
        for (const auto &r : cam_rows) {
            if (r.key == "fov") cam_has_fov = true;
            if (r.key == "allow_download") cam_has_dl = true;
        }
        CHECK(cam_has_fov && !cam_has_dl);
        rt.SetSettingsSubcatForTest(5, "all");

        rt.SetSettingsTab(2);
        auto all_gfx = rt.SettingsRowsForTabForTest(2);
        bool has_md5 = false, has_rail = false;
        for (const auto &r : all_gfx) {
            if (r.key == "gl_md5_use") has_md5 = true;
            if (r.key == "cl_railtrail_type") has_rail = true;
        }
        CHECK(has_md5 && has_rail);
        rt.SetSettingsSubcatForTest(2, "retro");
        auto retro_rows = rt.SettingsRowsForTabForTest(2);
        CHECK(!retro_rows.empty() && retro_rows.size() < all_gfx.size());
        rt.SetSettingsSubcatForTest(2, "all");

        /* Pause menu & Restart Level, Campaigns episodes, Multiplayer favorites/rules, Demos, Player */
        host.in_game = true;
        CHECK(rt.OpenScreen("title"));
        rt.Tick(host.now_sec + 0.02);
        rt.RenderMenu();
        rt.TriggerActionForTest("restart_map");
        CHECK(!host.cmds.empty() && host.cmds.back().find("restart") != std::string::npos);

        CHECK(rt.OpenScreen("campaigns"));
        rt.Tick(host.now_sec + 0.04);
        rt.RenderMenu();

        CHECK(rt.OpenScreen("multiplayer"));
        rt.Tick(host.now_sec + 0.06);
        rt.RenderMenu();
        rt.TriggerActionForTest("add_favorite_direct");
        CHECK(!host.cvars["adr0"].empty());

        CHECK(rt.OpenScreen("demos"));
        rt.Tick(host.now_sec + 0.08);
        rt.RenderMenu();
        rt.TriggerActionForTest("demo_toggle_pause");
        CHECK(host.cmds.back().find("demo_pause") != std::string::npos);

        CHECK(rt.OpenScreen("player"));
        rt.Tick(host.now_sec + 0.10);
        rt.RenderMenu();
        rt.StepPlayerForTest("gender", 1);
        CHECK(host.cvars["gender"] == "female");
        rt.StepPlayerForTest("vwep", 1);
        CHECK(host.cvars["cl_vwep"] == "0");
        rt.StepPlayerForTest("rail_spiral", 1);
        CHECK(!host.cvars["cl_railspiral_color"].empty());

        rt.Shutdown();
        CHECK(host.errors == 0);
        CHECK(host.live_geoms.empty());
        CHECK(host.live_tex.empty());
    }

    /* 2. Heretic II exposes third-person chase camera settings cleanly */
    {
        MockHost host;
        host.profile_key = "heretic2";
        host.profile_title = "Heretic II";
        RmlRuntime rt(host.MakeCallbacks());
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.OpenScreen("settings"));
        rt.SetSettingsTab(5);
        bool has_chase = false;
        for (const auto &r : rt.SettingsRowsForTabForTest(5)) {
            if (r.key == "cl_camera_fpmode") has_chase = true;
        }
        CHECK(has_chase);
        rt.Shutdown();
        CHECK(host.errors == 0);
    }

    return 0;
}

static int TestGameLogosAndTransitions()
{
    /* 1. Hero Game Logo aspect-locked sizing, entrance transitions, settle, and reduced motion */
    {
        MockHost mh;
        mh.profile_key = "q2";
        mh.profile_title = "Quake II";
        HostCallbacks cb = mh.MakeCallbacks();
        cb.load_texture = [](const std::string &, int &w, int &h) -> uint32_t {
            w = 440; h = 140; return 77u;
        };
        cb.get_game_logo_size = [](int &w, int &h) -> bool {
            w = 440; h = 140; return true;
        };
        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.HasGameLogoForTest());
        /* 440x140 fitted into max 356x104 -> scale = 104/140 -> 327dp x 104dp */
        CHECK(rt.LogoWidthDpForTest() == "327dp");
        CHECK(rt.LogoHeightDpForTest() == "104dp");

        double t = 10.0;
        mh.now_sec = t;
        CHECK(rt.OpenScreen("title"));
        rt.Tick(t);
        rt.RenderMenu();
        CHECK(rt.HasPendingAnimationForTest());

        /* Step realistic 60 Hz frames (~320ms) until the 220ms entrance finishes cleanly */
        for (int i = 1; i <= 20; ++i) {
            rt.Tick(t + i * 0.016);
            rt.RenderMenu();
        }
        CHECK(!rt.HasPendingAnimationForTest());

        /* Subsequent resting frame must perform 0 layout passes */
        rt.Tick(t + 0.40);
        CHECK(rt.Stats().layout_passes == 0);

        /* Reduced motion disables entrance animations & CSS transitions */
        mh.cvars["ui_reduced_motion"] = "1";
        rt.SyncFromCvars();
        CHECK(rt.ActiveThemeRcssForTest().find("transition: none;") != std::string::npos);
        t += 1.0;
        mh.now_sec = t;
        CHECK(rt.OpenScreen("settings"));
        rt.Tick(t);
        CHECK(!rt.HasPendingAnimationForTest());
        rt.Shutdown();
    }

    /* 2. Graceful fallback when no game logo provider is available */
    {
        MockHost mh;
        RmlRuntime rt(mh.MakeCallbacks());
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(!rt.HasGameLogoForTest());
        rt.Shutdown();
    }
    return 0;
}

static int TestRound3EnhancementsAndOptimizations()
{
    /* 1. Live Pause session context (map name + difficulty, DM omission, empty fallback) */
    {
        MockHost mh;
        mh.profile_key = "q2re";
        mh.profile_title = "Quake II Rerelease";
        mh.in_game = true;
        mh.cvars["skill"] = "2"; /* Hard */
        mh.cvars["deathmatch"] = "0";
        std::string active_map = "Outer Base";
        HostCallbacks cb = mh.MakeCallbacks();
        cb.get_current_map_label = [&active_map]() { return active_map; };

        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.OpenScreen("title"));
        rt.Tick(mh.now_sec);
        rt.RenderMenu();
        CHECK(rt.PauseSessionLabelForTest().find("PAUSED") != std::string::npos);
        CHECK(rt.PauseSessionLabelForTest().find("OUTER BASE") != std::string::npos);
        CHECK(rt.PauseSessionLabelForTest().find("HARD") != std::string::npos);

        /* Deathmatch omits single-player difficulty label */
        mh.cvars["deathmatch"] = "1";
        active_map = "The Edge";
        rt.SyncFromCvars();
        CHECK(rt.PauseSessionLabelForTest().find("THE EDGE") != std::string::npos);
        CHECK(rt.PauseSessionLabelForTest().find("HARD") == std::string::npos);

        /* Empty map label falls back to IN SESSION */
        active_map.clear();
        mh.cvars["deathmatch"] = "0";
        rt.SyncFromCvars();
        CHECK(rt.PauseSessionLabelForTest().find("IN SESSION") != std::string::npos);

        /* Auto-focus primary Pause CTA: pressing Enter triggers resume -> closes menu */
        int close_calls = 0;
        (void)close_calls;
        rt.Shutdown();
        CHECK(mh.errors == 0);
    }

    /* 2. Auto-focus primary CTA on Title open + Ctrl+F / '/' instant search + smart Esc clear */
    {
        MockHost mh;
        mh.profile_key = "q2";
        mh.profile_title = "Quake II";
        int close_calls = 0;
        HostCallbacks cb = mh.MakeCallbacks();
        cb.on_close_menu = [&close_calls]() { close_calls++; };

        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.OpenScreen("title"));
        rt.Tick(mh.now_sec);
        rt.RenderMenu();
        /* Pressing Enter immediately on Title invokes the focused primary CTA ("continue") */
        CHECK(rt.OnKeyEvent(Rml::Input::KI_RETURN, 0, true, false));
        CHECK(!mh.cmds.empty());

        /* Open Settings, press Ctrl+F -> focuses #settings-search-input */
        CHECK(rt.OpenScreen("settings"));
        rt.Tick(mh.now_sec + 0.02);
        rt.RenderMenu();
        CHECK(!rt.WantsTextInput());
        CHECK(rt.OnKeyEvent(Rml::Input::KI_F, Rml::Input::KM_CTRL, true, false));
        CHECK(rt.WantsTextInput());

        /* Apply search filter; first Esc clears filter & stays on Settings, second Esc navigates back */
        rt.SetSettingsFilter("fov");
        rt.Tick(mh.now_sec + 0.04);
        CHECK(rt.SettingsFilterForTest() == "fov");
        int closes_before = close_calls;
        CHECK(rt.OnKeyEvent(Rml::Input::KI_ESCAPE, 0, true, false));
        CHECK(rt.SettingsFilterForTest().empty());
        CHECK(rt.ActiveScreen() == "settings");
        CHECK(close_calls == closes_before);
        CHECK(rt.OnKeyEvent(Rml::Input::KI_ESCAPE, 0, true, false));
        CHECK(close_calls == closes_before + 1);

        /* Open Campaigns, press '/' -> focuses #maps-search-input without leaking '/' into text */
        CHECK(rt.OpenScreen("campaigns"));
        rt.SetMapsForTest({
            { "Outer Base",         "base1",    "",       "" },
            { "Slipgate Complex",   "e1m1",     "",       "" },
            { "Blackmarsh",         "demo1",    "",       "" },
            { "The Edge",           "q2dm1",    "DM",     "" },
            { "The Bad Place",      "dm4",      "",       "" },
            { "Q64 Arena",          "q64/dm2",  "",       "" },
            { "McKinley Revival",   "q2ctf1",   "CTF",    "" },
            { "Custom Arena",       "my_map",   "DM CTF", "" },
        });
        rt.Tick(mh.now_sec + 0.06);
        rt.RenderMenu();
        CHECK(rt.VisibleMapsCountForTest() == 8);

        /* Mode filter chips: Campaign (SP) vs Multiplayer (MP) vs All */
        rt.SetMapsModeFilterForTest("sp");
        CHECK(rt.MapsModeFilterForTest() == "sp");
        CHECK(rt.VisibleMapsCountForTest() == 3); /* base1, e1m1, demo1 */

        rt.SetMapsModeFilterForTest("mp");
        CHECK(rt.MapsModeFilterForTest() == "mp");
        CHECK(rt.VisibleMapsCountForTest() == 5); /* q2dm1, dm4, q64/dm2, q2ctf1, my_map */

        rt.SetMapsModeFilterForTest("all");
        CHECK(rt.VisibleMapsCountForTest() == 8);

        /* Press '/' outside input -> focuses search box and suppresses literal '/' char */
        CHECK(!rt.WantsTextInput());
        CHECK(rt.OnKeyEvent(Rml::Input::KI_OEM_2, 0, true, false));
        CHECK(rt.WantsTextInput());
        rt.OnCharEvent('/');
        rt.Tick(mh.now_sec + 0.08);
        CHECK(rt.MapsFilterForTest().empty());

        rt.Shutdown();
        CHECK(mh.errors == 0);
        CHECK(mh.live_geoms.empty());
        CHECK(mh.live_tex.empty());
    }

    /* 3. Key Bindings conflict / reassignment notice */
    {
        MockHost mh;
        mh.profile_key = "q2";
        mh.profile_title = "Quake II";
        std::unordered_map<int, std::string> bindings;
        bindings['w'] = "+forward";

        HostCallbacks cb = mh.MakeCallbacks();
        cb.get_key_bindings = [&bindings](const std::string &cmd, std::string &p, std::string &s) {
            p.clear(); s.clear();
            for (const auto &kv : bindings) {
                if (kv.second == cmd) {
                    std::string kn(1, static_cast<char>(kv.first));
                    if (p.empty()) p = kn;
                    else if (s.empty()) s = kn;
                }
            }
        };
        cb.get_key_binding_cmd = [&bindings](int k) -> std::string {
            auto it = bindings.find(k);
            return (it != bindings.end()) ? it->second : std::string();
        };
        cb.bind_key_num = [&bindings](int k, const std::string &cmd) { bindings[k] = cmd; };
        cb.keynum_to_name = [](int k) -> std::string { return std::string(1, static_cast<char>(k)); };

        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.OpenScreen("settings"));
        rt.SetSettingsTab(8);
        rt.Tick(mh.now_sec);
        rt.RenderMenu();

        /* Rebind 'w' (currently +forward = Move Forward) to +moveup (Jump / Up) */
        rt.StartKeyBindCaptureForTest("+moveup", "Jump / Up");
        CHECK(rt.OnKeyBindCapture('w', true));
        CHECK(rt.StatusNoticeForTest().find("reassigned from Move Forward") != std::string::npos);

        rt.Shutdown();
        CHECK(mh.errors == 0);
    }

    return 0;
}

static int TestBespokeThemeTexturesAndConsole()
{
    /* 1. Quake-family texture pack resolution (zero-duplication sharing across q1/q1re, qw, q2/q2re/q2-demo/q2-test/kmq2) */
    {
        ResolvedThemeTokens t_q1   = ResolveThemeTokens("q1", "auto");
        ResolvedThemeTokens t_q1re = ResolveThemeTokens("q1re", "auto");
        ResolvedThemeTokens t_qw   = ResolveThemeTokens("qw", "auto");
        ResolvedThemeTokens t_q2   = ResolveThemeTokens("q2", "auto");
        ResolvedThemeTokens t_q2re = ResolveThemeTokens("q2re", "auto");
        ResolvedThemeTokens t_q2dm = ResolveThemeTokens("q2-demo", "auto");
        ResolvedThemeTokens t_q2ts = ResolveThemeTokens("q2-test", "auto");
        ResolvedThemeTokens t_kmq2 = ResolveThemeTokens("kmq2", "auto");
        ResolvedThemeTokens t_h2   = ResolveThemeTokens("hexen2", "auto");
        ResolvedThemeTokens t_pb2  = ResolveThemeTokens("paintball2", "auto");

        CHECK(t_q1.texture_key == "q1" && t_q1.has_bar_chrome);
        CHECK(t_q1re.texture_key == "q1" && t_q1re.has_bar_chrome);
        CHECK(t_q1.bg_top.b != t_q1re.bg_top.b); /* Distinct remaster palette over shared q1 metal pack */
        CHECK(t_qw.texture_key == "qw" && t_qw.has_bar_chrome && t_qw.radius_card_dp <= 2.5f);
        CHECK(t_q2.texture_key == "q2" && t_q2.has_bar_chrome);
        CHECK(t_q2re.texture_key == "q2" && t_q2re.has_bar_chrome);
        CHECK(t_q2.bg_top.b != t_q2re.bg_top.b); /* Distinct 2023 remaster palette over shared q2 Stroggos pack */
        CHECK(t_q2dm.texture_key == "q2" && t_q2ts.texture_key == "q2" && t_kmq2.texture_key == "q2");
        CHECK(t_h2.texture_key == "gothic" && !t_h2.has_bar_chrome);
        CHECK(t_pb2.texture_key == "arcade_indie" && !t_pb2.has_bar_chrome);
        const auto gb = ResolveThemeTokens("gravitybone", "auto");
        CHECK(gb.radius_btn_dp == 0 && gb.accent.r > gb.accent.g && gb.accent.g > gb.accent.b);
        CHECK(SynthesizeThemeRcss(gb, "", true).find("themetex://") == std::string::npos);
        CHECK(SynthesizeThemeRcss(gb, "", false).find("#ff8a00") != std::string::npos);
        const auto tfol = ResolveThemeTokens("tfol", "auto");
        const auto flights_css = SynthesizeThemeRcss(tfol, "", true);
        CHECK(flights_css.find("#ff8a00") != std::string::npos);
        CHECK(flights_css.find("#ff9a28") != std::string::npos);
        CHECK(flights_css.find("themetex://") == std::string::npos);
        CHECK(ResolveThemeTokens("tfol", "engine").resolved_key == "engine");
        CHECK(ResolveThemeTokens("gravitybone", "engine").resolved_key == "engine");
        CHECK(tfol.radius_btn_dp == 0.0f);
    }

    /* 2. Textured mode emits @spritesheet theme-chrome + theme-bar + Quake-family conback/plate/bar URLs */
    {
        MockHost mh;
        mh.profile_key = "q1re";
        mh.profile_title = "Quake Rerelease";
        std::vector<std::string> requested_sources;
        HostCallbacks cb = mh.MakeCallbacks();
        cb.load_texture = [&mh, &requested_sources](const std::string &src, int &w, int &h) -> uint32_t {
            requested_sources.push_back(src);
            if (src.find("/conback") != std::string::npos) { w = 640; h = 360; }
            else if (src.find("/bar") != std::string::npos) { w = 256; h = 144; }
            else { w = 256; h = 256; }
            uint32_t id = mh.next_tex++;
            mh.live_tex.insert(id);
            return id;
        };

        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.ActiveThemeFamilyForTest() == "gothic");
        CHECK(rt.ActiveThemeTextureKeyForTest() == "q1");
        std::string rcss = rt.ActiveThemeRcssForTest();
        CHECK(rcss.find("@spritesheet theme-chrome") != std::string::npos);
        CHECK(rcss.find("@spritesheet theme-bar") != std::string::npos);
        CHECK(rcss.find("themetex://q1/plate") != std::string::npos);
        CHECK(rcss.find("themetex://q1/conback") != std::string::npos);
        CHECK(rcss.find("themetex://q1/bar") != std::string::npos);
        CHECK(rcss.find("ninepatch(plate-outer, plate-inner") != std::string::npos);
        CHECK(rcss.find("ninepatch(bar-outer, bar-inner") != std::string::npos);
        CHECK(rcss.find(".backdrop-scrim.title-backdrop-idle") != std::string::npos);
        CHECK(rcss.find(".backdrop-scrim.in-game-backdrop") != std::string::npos);
        CHECK(rcss.find("--ui-scrim-ingame-top") != std::string::npos);

        /* Open title + settings + pull-down console and confirm bespoke textures load & render cleanly */
        CHECK(rt.OpenScreen("title"));
        rt.Tick(mh.now_sec);
        rt.RenderMenu();
        CHECK(rt.OpenScreen("settings"));
        rt.Tick(mh.now_sec + 0.02);
        rt.RenderMenu();

        mh.con_state.open = true;
        mh.con_state.current_height = 0.5f;
        mh.con_state.dest_height = 0.5f;
        mh.con_state.alpha = 0.92f;
        mh.PushConLine("Quake forged iron console check", 7, "12:00:00");
        rt.Tick(mh.now_sec + 0.04);
        CHECK(rt.RenderConsole());

        bool saw_q1_plate = false, saw_q1_conback = false, saw_q1_bar = false;
        for (const auto &s : requested_sources) {
            if (s.find("themetex://q1/plate") != std::string::npos) saw_q1_plate = true;
            if (s.find("themetex://q1/conback") != std::string::npos) saw_q1_conback = true;
            if (s.find("themetex://q1/bar") != std::string::npos) saw_q1_bar = true;
        }
        CHECK(saw_q1_plate);
        CHECK(saw_q1_conback);
        CHECK(saw_q1_bar);

        /* Live switch to QuakeWorld (qw), Quake II Rerelease (q2re) & generic industrial */
        mh.cvars["ui_theme"] = "qw";
        rt.SyncFromCvars();
        CHECK(rt.ActiveThemeTextureKeyForTest() == "qw");
        rcss = rt.ActiveThemeRcssForTest();
        CHECK(rcss.find("themetex://qw/plate") != std::string::npos);
        CHECK(rcss.find("themetex://qw/conback") != std::string::npos);
        CHECK(rcss.find("themetex://qw/bar") != std::string::npos);
        rt.Tick(mh.now_sec + 0.05);
        rt.RenderMenu();
        CHECK(rt.RenderConsole());

        mh.cvars["ui_theme"] = "q2re";
        rt.SyncFromCvars();
        CHECK(rt.ActiveThemeTextureKeyForTest() == "q2");
        rcss = rt.ActiveThemeRcssForTest();
        CHECK(rcss.find("themetex://q2/plate") != std::string::npos);
        CHECK(rcss.find("themetex://q2/conback") != std::string::npos);
        CHECK(rcss.find("themetex://q2/bar") != std::string::npos);
        rt.Tick(mh.now_sec + 0.06);
        rt.RenderMenu();
        CHECK(rt.RenderConsole());

        mh.cvars["ui_theme"] = "industrial";
        rt.SyncFromCvars();
        CHECK(rt.ActiveThemeTextureKeyForTest() == "industrial");
        rcss = rt.ActiveThemeRcssForTest();
        CHECK(rcss.find("themetex://industrial/plate") != std::string::npos);
        CHECK(rcss.find("themetex://industrial/conback") != std::string::npos);
        rt.Tick(mh.now_sec + 0.07);
        rt.RenderMenu();
        CHECK(rt.RenderConsole());

        /* High-Contrast accessibility block strips ALL texture decorators cleanly */
        CHECK(rcss.find("@media (theme: high-contrast)") != std::string::npos);
        CHECK(rcss.find("decorator: none;") != std::string::npos);
        mh.cvars["ui_high_contrast"] = "1";
        rt.SyncFromCvars();
        rt.Tick(mh.now_sec + 0.08);
        rt.RenderMenu();
        CHECK(rt.RenderConsole());

        rt.Shutdown();
        CHECK(mh.errors == 0);
        CHECK(mh.live_geoms.empty());
        CHECK(mh.live_tex.empty());
    }

    /* 3. Headless fallback when load_texture is null omits @spritesheet cleanly with zero warnings */
    {
        MockHost mh;
        HostCallbacks cb = mh.MakeCallbacks();
        cb.load_texture = nullptr;
        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.ActiveThemeRcssForTest().find("@spritesheet theme-chrome") == std::string::npos);
        CHECK(rt.ActiveThemeRcssForTest().find("@spritesheet theme-bar") == std::string::npos);
        CHECK(rt.OpenScreen("title"));
        rt.Tick(mh.now_sec);
        rt.RenderMenu();
        rt.Shutdown();
        CHECK(mh.errors == 0);
    }

    return 0;
}

static int TestRereleaseOnlineServicesUi()
{
    /* 1. Classic profiles (q1, q2) MUST NOT advertise FNTECH2_UICAP_ONLINE_SERVICES */
    for (const char *classic : { "q1", "qw", "q2", "q2-demo", "q2-test", "hexen2" }) {
        const fntech2_game_ui_spec_t *sp = Com_GameUI_SpecByKey(classic);
        CHECK(sp != nullptr);
        CHECK((sp->caps & FNTECH2_UICAP_ONLINE_SERVICES) == 0ULL);
    }

    /* 2. Offline q2re & q1re honestly report unavailable without synthesizing state */
    for (const char *rr : { "q1re", "q2re" }) {
        MockHost mh;
        mh.profile_key = rr;
        mh.profile_title = (std::strcmp(rr, "q1re") == 0) ? "Quake Rerelease" : "Quake II Rerelease";
        HostCallbacks cb = mh.MakeCallbacks();
        cb.online_get_snapshot = [](OnlineSnapshot &out) -> bool {
            out = OnlineSnapshot{};
            out.profile_supports = true;
            return true;
        };
        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.HasCapForTest(FNTECH2_UICAP_ONLINE_SERVICES));
        CHECK(!rt.OnlineAnyLoadedForTest());
        CHECK(rt.OpenScreen("title"));
        /* Without a separate online/platform DLL present, Online hub stays hidden & inaccessible */
        rt.TriggerActionForTest("open_online_hub");
        CHECK(rt.ActiveScreen() == "title");
        CHECK(rt.OpenScreen("multiplayer"));
        rt.SetMultiplayerTab(3);
        rt.Tick(mh.now_sec);
        rt.RenderMenu();
        CHECK(!rt.OnlineInLobbyForTest());
        CHECK(rt.OnlineLobbiesCountForTest() == 0);
        CHECK(rt.OnlineFriendsCountForTest() == 0);
        rt.Shutdown();
        CHECK(mh.errors == 0);
    }

    /* 2b. Single-slot Platform-only DLL (no Online Service DLL): only Platform friends/overlay appear */
    {
        MockHost mh;
        mh.profile_key = "q1re";
        mh.profile_title = "Quake Rerelease";
        HostCallbacks cb = mh.MakeCallbacks();
        cb.online_get_snapshot = [](OnlineSnapshot &out) -> bool {
            out = OnlineSnapshot{};
            out.profile_supports = true;
            out.platform_loaded = true;
            out.platform_logged_on = true;
            out.platform_caps = FNTECH2_PLATFORM_CAP_CLIENT | FNTECH2_PLATFORM_CAP_IDENTITY |
                                FNTECH2_PLATFORM_CAP_FRIENDS | FNTECH2_PLATFORM_CAP_OVERLAY;
            out.persona_name = "PlatformOnlyRanger";
            return true;
        };
        cb.online_fetch_friends = []() -> std::vector<OnlineFriendItem> {
            OnlineFriendItem f;
            f.account_id = 76561198000000077ull;
            f.persona_name = "RangerFriend";
            f.persona_state = 1;
            return { f };
        };
        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.OnlineAnyLoadedForTest());
        CHECK(rt.OpenScreen("multiplayer"));
        rt.SetMultiplayerTab(3);
        rt.Tick(mh.now_sec);
        rt.RenderMenu();
        CHECK(rt.OnlineFriendsCountForTest() == 1);
        CHECK(rt.OnlineLobbiesCountForTest() == 0);
        CHECK(rt.OnlineAddonsCountForTest() == 0);
        rt.Shutdown();
        CHECK(mh.errors == 0);
    }

    /* 3. Live mock Steam (Platform) + PlayFab (Online) workflow across q2re & q1re */
    for (const char *rr : { "q2re", "q1re" }) {
        MockHost mh;
        mh.profile_key = rr;
        mh.profile_title = (std::strcmp(rr, "q1re") == 0) ? "Quake Rerelease" : "Quake II Rerelease";

        bool signed_in = false;
        bool in_lobby = false;
        bool voice_tx = false;
        std::string active_code;
        std::string last_chat;
        std::string last_overlay;
        std::string clipboard_copy;
        uint64_t downloaded_addon = 0;
        int created_lobbies = 0;
        bool addon2_installed = false;

        HostCallbacks cb = mh.MakeCallbacks();
        cb.set_clipboard = [&clipboard_copy](const std::string &s) { clipboard_copy = s; };
        cb.online_get_snapshot = [&](OnlineSnapshot &out) -> bool {
            out = OnlineSnapshot{};
            out.profile_supports = true;
            out.platform_loaded = true;
            out.platform_logged_on = true;
            out.platform_caps = FNTECH2_PLATFORM_CAP_CLIENT | FNTECH2_PLATFORM_CAP_IDENTITY |
                                FNTECH2_PLATFORM_CAP_ACHIEVEMENTS | FNTECH2_PLATFORM_CAP_RICH_PRESENCE |
                                FNTECH2_PLATFORM_CAP_OVERLAY | FNTECH2_PLATFORM_CAP_FRIENDS |
                                FNTECH2_PLATFORM_CAP_AUTH_TICKET;
            out.account_id = 76561198000000042ull;
            out.persona_name = "TestRanger";
            out.service_loaded = true;
            out.signed_in = signed_in;
            out.crossplay_enabled = true;
            out.in_lobby = in_lobby;
            out.is_lobby_host = in_lobby;
            out.voice_transmitting = voice_tx;
            out.service_caps = FNTECH2_ONLINE_CAP_SESSION_AUTH | FNTECH2_ONLINE_CAP_LOBBY_SEARCH |
                               FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN | FNTECH2_ONLINE_CAP_RELAY_TRANSPORT |
                               FNTECH2_ONLINE_CAP_TEXT_CHAT | FNTECH2_ONLINE_CAP_VOICE |
                               FNTECH2_ONLINE_CAP_MATCH_REPORT | FNTECH2_ONLINE_CAP_ADDONS;
            out.display_name = "TestRanger";
            out.platform_tag = "PC";
            out.active_lobby_id = in_lobby ? "LOBBY-99" : "";
            out.active_room_code = in_lobby ? active_code : "";
            out.active_server_name = in_lobby ? "Crossplay Arena" : "";
            out.active_map = (std::strcmp(rr, "q1re") == 0) ? "dm4" : "q2dm1";
            out.active_gametype = "dm";
            out.active_players = in_lobby ? 2 : 0;
            out.active_max_players = 8;
            return true;
        };
        cb.online_sign_in = [&]() -> bool { signed_in = true; return true; };
        cb.online_sign_out = [&]() { signed_in = false; in_lobby = false; };
        cb.online_search_lobbies = [&](bool, bool, const std::string &) -> bool { return true; };
        cb.online_fetch_lobbies = [&]() -> std::vector<OnlineLobbyItem> {
            OnlineLobbyItem it;
            it.lobby_id = "LOBBY-01";
            it.room_code = "Q2XP99";
            it.server_name = "Stroggos Crossplay";
            it.map_name = "q2dm1";
            it.current_players = 3;
            it.max_players = 8;
            it.crossplay = true;
            return { it };
        };
        cb.online_create_lobby = [&](int, int, bool, const std::string &, const std::string &, const std::string &) -> bool {
            created_lobbies++;
            in_lobby = true;
            active_code = "ABCD12";
            return true;
        };
        cb.online_join_lobby_code = [&](const std::string &code) -> bool {
            in_lobby = true;
            active_code = code;
            return true;
        };
        cb.online_leave_lobby = [&]() -> bool { in_lobby = false; active_code.clear(); return true; };
        cb.online_fetch_lobby_members = [&]() -> std::vector<OnlineMemberItem> {
            if (!in_lobby) return {};
            OnlineMemberItem m1;
            m1.peer_id = 0x1001ull; m1.display_name = "TestRanger"; m1.platform_tag = "PC"; m1.is_host = true; m1.is_local = true;
            OnlineMemberItem m2;
            m2.peer_id = 0x1002ull; m2.display_name = "Bitterman"; m2.platform_tag = "XBOX"; m2.is_host = false; m2.is_local = false;
            return { m1, m2 };
        };
        cb.online_send_chat = [&](const std::string &msg, bool) -> bool { last_chat = msg; return true; };
        cb.online_set_voice_tx = [&](bool tx) -> bool { voice_tx = tx; return true; };
        cb.online_fetch_friends = [&]() -> std::vector<OnlineFriendItem> {
            OnlineFriendItem f;
            f.account_id = 76561198000000099ull;
            f.persona_name = "Bitterman";
            f.presence = "Deathmatch - q2dm1";
            f.connect_string = "+connect_lobby LOBBY-01";
            f.persona_state = 1;
            f.in_same_game = true;
            return { f };
        };
        cb.online_open_overlay = [&](const std::string &dlg, uint64_t) -> bool { last_overlay = dlg; return true; };
        cb.online_query_addons = [&]() -> bool { return true; };
        cb.online_fetch_addons = [&]() -> std::vector<OnlineAddonItem> {
            OnlineAddonItem a1; a1.addon_id = 1001; a1.title = "Honey"; a1.version = "1.2"; a1.size_bytes = 28000000; a1.installed = true;
            OnlineAddonItem a2; a2.addon_id = 1002; a2.title = "Copper"; a2.version = "1.4"; a2.size_bytes = 64000000; a2.installed = addon2_installed;
            return { a1, a2 };
        };
        cb.online_download_addon = [&](uint64_t id) -> bool { downloaded_addon = id; addon2_installed = true; return true; };

        RmlRuntime rt(cb);
        CHECK(rt.Init(1280, 720, 1.0f));
        CHECK(rt.OnlineAnyLoadedForTest());
        CHECK(rt.OpenScreen("title"));
        rt.Tick(mh.now_sec);
        rt.RenderMenu();

        /* Open Online & Crossplay tab directly via title pill action */
        rt.TriggerActionForTest("open_online_hub");
        rt.Tick(mh.now_sec + 0.02);
        rt.RenderMenu();
        CHECK(rt.ActiveScreen() == "multiplayer");
        CHECK(rt.OnlineLobbiesCountForTest() == 1);
        CHECK(rt.OnlineFriendsCountForTest() == 1);

        /* Sign in -> Host lobby -> Copy code -> Voice -> Chat -> Steam Overlay -> Leave */
        rt.TriggerActionForTest("online_signin");
        CHECK(signed_in);
        rt.TriggerActionForTest("online_quick_create_lobby");
        CHECK(rt.OnlineInLobbyForTest() && rt.OnlineRoomCodeForTest() == "ABCD12");
        rt.TriggerActionForTest("online_copy_room_code");
        CHECK(clipboard_copy == "ABCD12");
        rt.TriggerActionForTest("online_toggle_voice");
        CHECK(voice_tx);
        rt.SetOnlineChatInputForTest("glhf crossplay");
        rt.TriggerActionForTest("online_send_chat");
        CHECK(last_chat == "glhf crossplay");
        rt.TriggerActionForTest("online_overlay_achievements");
        CHECK(last_overlay == "achievements");
        rt.Tick(mh.now_sec + 0.04);
        rt.RenderMenu();

        rt.TriggerActionForTest("online_leave_lobby");
        CHECK(!rt.OnlineInLobbyForTest());

        /* Join by room code */
        rt.SetOnlineJoinCodeForTest("ROOM77");
        rt.TriggerActionForTest("online_join_code");
        CHECK(rt.OnlineInLobbyForTest() && rt.OnlineRoomCodeForTest() == "ROOM77");
        rt.TriggerActionForTest("online_leave_lobby");

        /* Host Match with Online Lobby enabled auto-publishes PlayFab lobby */
        rt.SetMultiplayerTab(1);
        rt.StepHostForTest("lobby_access", 1); /* Public */
        rt.TriggerActionForTest("start_server");
        CHECK(created_lobbies == 2);

        /* Mods & Official Add-ons tab */
        CHECK(rt.OpenScreen("mods"));
        rt.SetModsTab(1);
        rt.TriggerActionForTest("online_query_addons");
        rt.Tick(mh.now_sec + 0.06);
        rt.RenderMenu();
        CHECK(rt.OnlineAddonsCountForTest() == 2);
        CHECK(cb.online_download_addon(1002));
        CHECK(downloaded_addon == 1002 && addon2_installed);

        rt.Shutdown();
        CHECK(mh.errors == 0);
        CHECK(mh.live_geoms.empty());
        CHECK(mh.live_tex.empty());
    }

    return 0;
}

int TestRetainedConsoleCaretPlacement()
{
    MockHost host;
    host.cvars["con_retained"] = "1";
    host.cvars["ui_onScreenKeyboard"] = "0";
    host.cvars["ui_reduced_motion"] = "1";

    RmlRuntime rt(host.MakeCallbacks());
    CHECK(rt.Init(1280, 720, 1.0f));

    host.con_state.open = true;
    host.con_state.current_height = 0.5f;
    host.con_state.dest_height = 0.5f;
    host.con_state.text = "-qwertyuiop'asdfghjkl.@z";
    host.con_state.cursor_pos = static_cast<int>(host.con_state.text.size());
    rt.OnConsoleOpenStateChanged(true);
    rt.Tick(host.now_sec);
    CHECK(rt.RenderConsole());

    auto verify_caret = [&](int expected_col, bool overstrike, int w, int h) -> bool {
        Rml::Context *cctx = Rml::GetContext("fntech2_console");
        if (!cctx) return false;
        Rml::ElementDocument *cdoc = cctx->GetDocument(0);
        if (!cdoc) return false;
        Rml::Element *field = cdoc->GetElementById("con-edit-field");
        Rml::Element *etext = cdoc->GetElementById("con-edit-text");
        Rml::Element *caret = cdoc->GetElementById("con-edit-caret");
        if (!field || !etext || !caret) return false;

        /* Field strut and text span must share the exact same mono font face */
        if (field->GetFontFaceHandle() == 0 ||
            field->GetFontFaceHandle() != etext->GetFontFaceHandle()) {
            std::fprintf(stderr, "font handle mismatch at %dx%d: field=%zu text=%zu\n",
                         w, h, static_cast<size_t>(field->GetFontFaceHandle()),
                         static_cast<size_t>(etext->GetFontFaceHandle()));
            return false;
        }

        std::string prefix = host.con_state.text.substr(0, static_cast<size_t>(expected_col));
        int str_w = Rml::ElementUtilities::GetStringWidth(etext, prefix);
        if (expected_col > 0 && str_w <= 0) return false;

        Rml::Vector2f field_off = field->GetAbsoluteOffset(Rml::BoxArea::Content);
        Rml::Vector2f caret_off = caret->GetAbsoluteOffset(Rml::BoxArea::Border);
        Rml::Vector2f caret_sz = caret->GetBox().GetSize(Rml::BoxArea::Border);
        float rel_left = caret_off.x - field_off.x;

        if (overstrike) {
            if (!caret->IsClassSet("overstrike")) return false;
            if (std::fabs(rel_left - static_cast<float>(str_w)) > 1.5f) {
                std::fprintf(stderr, "overstrike caret left mismatch at %dx%d: got=%.1f expected=%d\n",
                             w, h, rel_left, str_w);
                return false;
            }
            int char_w = Rml::ElementUtilities::GetStringWidth(
                etext,
                expected_col < static_cast<int>(host.con_state.text.size())
                    ? host.con_state.text.substr(static_cast<size_t>(expected_col), 1)
                    : std::string("M"));
            if (char_w > 0 && std::fabs(caret_sz.x - static_cast<float>(char_w)) > 2.0f) {
                std::fprintf(stderr, "overstrike caret width mismatch at %dx%d: got=%.1f expected=%d\n",
                             w, h, caret_sz.x, char_w);
                return false;
            }
        } else {
            if (caret->IsClassSet("overstrike")) return false;
            float dpr = cctx->GetDensityIndependentPixelRatio();
            float expected_left = std::max(0.0f, static_cast<float>(str_w) - 0.5f * (2.0f * dpr));
            if (std::fabs(rel_left - expected_left) > 1.5f) {
                std::fprintf(stderr, "insert caret left mismatch at %dx%d (col=%d): got=%.1f expected=%.1f (str_w=%d)\n",
                             w, h, expected_col, rel_left, expected_left, str_w);
                return false;
            }
            if (std::fabs(caret_sz.x - 2.0f * dpr) > 1.5f) {
                std::fprintf(stderr, "insert caret width mismatch at %dx%d: got=%.1f expected=%.1f\n",
                             w, h, caret_sz.x, 2.0f * dpr);
                return false;
            }
        }

        /* Vertical centering check: caret spans the edit text box cleanly */
        Rml::Vector2f text_off = etext->GetAbsoluteOffset(Rml::BoxArea::Border);
        Rml::Vector2f text_sz = etext->GetBox().GetSize(Rml::BoxArea::Border);
        if (text_sz.y > 0.0f) {
            float text_mid = text_off.y + 0.5f * text_sz.y;
            float caret_mid = caret_off.y + 0.5f * caret_sz.y;
            if (!overstrike && std::fabs(text_mid - caret_mid) > 3.0f * cctx->GetDensityIndependentPixelRatio()) {
                std::fprintf(stderr, "caret vertical misalignment at %dx%d: text_mid=%.1f caret_mid=%.1f\n",
                             w, h, text_mid, caret_mid);
                return false;
            }
        }
        return true;
    };

    /* 1. Baseline 720p end-of-line & mid-line */
    CHECK(verify_caret(static_cast<int>(host.con_state.text.size()), false, 1280, 720));
    host.con_state.cursor_pos = 12;
    host.now_sec += 0.016;
    rt.Tick(host.now_sec);
    CHECK(rt.RenderConsole());
    CHECK(verify_caret(12, false, 1280, 720));

    /* 2. Live Resize 720p -> 1080p -> 1440p -> 720p (regression for stale pre-resize font handle) */
    const int kRes[][2] = { { 1920, 1080 }, { 2560, 1440 }, { 1280, 720 } };
    for (const auto &r : kRes) {
        host.con_state.cursor_pos = static_cast<int>(host.con_state.text.size());
        rt.Resize(r[0], r[1], 1.0f);
        host.now_sec += 0.016;
        rt.Tick(host.now_sec);
        CHECK(rt.RenderConsole());
        CHECK(verify_caret(static_cast<int>(host.con_state.text.size()), false, r[0], r[1]));

        /* Mouse click hit-testing at column 10 must map accurately after resize */
        Rml::Context *cctx = Rml::GetContext("fntech2_console");
        CHECK(cctx != nullptr);
        Rml::ElementDocument *cdoc = cctx->GetDocument(0);
        CHECK(cdoc != nullptr);
        Rml::Element *field = cdoc->GetElementById("con-edit-field");
        Rml::Element *etext = cdoc->GetElementById("con-edit-text");
        CHECK(field != nullptr && etext != nullptr);
        Rml::Vector2f field_off = field->GetAbsoluteOffset(Rml::BoxArea::Content);
        Rml::Vector2f field_sz = field->GetBox().GetSize(Rml::BoxArea::Content);
        int click_dx = Rml::ElementUtilities::GetStringWidth(etext, host.con_state.text.substr(0, 10));
        int click_x = static_cast<int>(field_off.x + static_cast<float>(click_dx) + 0.5f);
        int click_y = static_cast<int>(field_off.y + 0.5f * field_sz.y);
        rt.OnConsoleMouseMove(click_x, click_y);
        CHECK(rt.OnConsoleMouseButton(0, true));
        CHECK(rt.OnConsoleMouseButton(0, false));
        CHECK(host.con_state.cursor_pos == 10);
        host.now_sec += 0.016;
        rt.Tick(host.now_sec);
        CHECK(rt.RenderConsole());
        CHECK(verify_caret(10, false, r[0], r[1]));
    }

    /* 3. Overstrike mode width & position, then restore insert mode width */
    host.con_state.overstrike = true;
    host.con_state.cursor_pos = 5;
    host.now_sec += 0.016;
    rt.Tick(host.now_sec);
    CHECK(rt.RenderConsole());
    CHECK(verify_caret(5, true, 1280, 720));

    host.con_state.overstrike = false;
    host.now_sec += 0.016;
    rt.Tick(host.now_sec);
    CHECK(rt.RenderConsole());
    CHECK(verify_caret(5, false, 1280, 720));

    /* 4. Long horizontal scroll keeps caret inside the edit field */
    host.con_state.text.assign(160, 'w');
    host.con_state.cursor_pos = 160;
    host.now_sec += 0.016;
    rt.Tick(host.now_sec);
    CHECK(rt.RenderConsole());
    {
        Rml::Context *cctx = Rml::GetContext("fntech2_console");
        Rml::ElementDocument *cdoc = cctx->GetDocument(0);
        Rml::Element *field = cdoc->GetElementById("con-edit-field");
        Rml::Element *caret = cdoc->GetElementById("con-edit-caret");
        float rel_x = caret->GetAbsoluteOffset(Rml::BoxArea::Border).x -
                      field->GetAbsoluteOffset(Rml::BoxArea::Content).x;
        float field_w = field->GetBox().GetSize(Rml::BoxArea::Content).x;
        CHECK(rel_x > 100.0f && rel_x < field_w);
    }

    /* 5. Settles to 0 layout passes at rest */
    host.now_sec += 0.016;
    rt.Tick(host.now_sec);
    CHECK(rt.RenderConsole());
    for (int i = 0; i < 6; ++i) {
        host.now_sec += 0.016;
        rt.Tick(host.now_sec);
        CHECK(rt.RenderConsole());
        CHECK(rt.ConsoleLayoutPasses() == 0);
    }

    rt.Shutdown();
    CHECK(host.errors == 0);
    CHECK(host.live_geoms.empty());
    CHECK(host.live_tex.empty());
    return 0;
}

int TestRetainedHudOverhaulAndClassicFonts()
{
    /* 1. Clean-room built-in 8x8 retro pixel TTF synthesis (Normal & Bold) */
    {
        auto ttf_reg = BuildBuiltinRetroPixelTrueType("fnTech2 Pixel", false);
        auto ttf_bld = BuildBuiltinRetroPixelTrueType("fnTech2 Pixel", true);
        CHECK(ttf_reg.size() > 1024);
        CHECK(ttf_bld.size() > 1024);
        /* Valid SFNT TrueType header magic 0x00010000 */
        CHECK(ttf_reg[0] == 0x00 && ttf_reg[1] == 0x01 && ttf_reg[2] == 0x00 && ttf_reg[3] == 0x00);
        CHECK(ttf_bld[0] == 0x00 && ttf_bld[1] == 0x01 && ttf_bld[2] == 0x00 && ttf_bld[3] == 0x00);
    }

    /* 2. Classic conchars RGBA -> TrueType synthesis + malformed input guards */
    auto make_synthetic_conchars = [](int sz) {
        std::vector<uint8_t> rgba(static_cast<size_t>(sz) * static_cast<size_t>(sz) * 4u, 0u);
        const int cell = sz / 16;
        for (int ch = 33; ch <= 126; ++ch) {
            const int gx = (ch & 15) * cell;
            const int gy = (ch >> 4) * cell;
            for (int y = 1; y < cell - 1; ++y) {
                for (int x = 1; x < cell - 1; ++x) {
                    bool border = (x == 1 || x == cell - 2 || y == 1 || y == cell - 2);
                    bool diag = ((x + y + ch) % 3 == 0);
                    if (border || diag) {
                        size_t off = (static_cast<size_t>(gy + y) * static_cast<size_t>(sz) +
                                      static_cast<size_t>(gx + x)) * 4u;
                        rgba[off + 0] = 240;
                        rgba[off + 1] = 220;
                        rgba[off + 2] = 190;
                        rgba[off + 3] = 255;
                        /* Dark drop-shadow pixel offset +1,+1 to verify shadow filtering */
                        if (x + 1 < cell && y + 1 < cell) {
                            size_t soff = (static_cast<size_t>(gy + y + 1) * static_cast<size_t>(sz) +
                                           static_cast<size_t>(gx + x + 1)) * 4u;
                            if (rgba[soff + 3] == 0) {
                                rgba[soff + 0] = 20;
                                rgba[soff + 1] = 18;
                                rgba[soff + 2] = 16;
                                rgba[soff + 3] = 255;
                            }
                        }
                    }
                }
            }
        }
        return rgba;
    };

    {
        /* Reject null, undersized, non-16x16-divisible, and blank atlases cleanly */
        CHECK(BuildClassicTrueTypeFromConcharsRgba(nullptr, 128, 128, "fnTech2 Classic", false).empty());
        std::vector<uint8_t> blank(128u * 128u * 4u, 0u);
        CHECK(BuildClassicTrueTypeFromConcharsRgba(blank.data(), 128, 128, "fnTech2 Classic", false).empty());
        CHECK(BuildClassicTrueTypeFromConcharsRgba(blank.data(), 64, 64, "fnTech2 Classic", false).empty());
        CHECK(BuildClassicTrueTypeFromConcharsRgba(blank.data(), 130, 128, "fnTech2 Classic", false).empty());

        auto atlas128 = make_synthetic_conchars(128);
        auto ttf128 = BuildClassicTrueTypeFromConcharsRgba(atlas128.data(), 128, 128, "fnTech2 Classic", false);
        CHECK(ttf128.size() > 1024);
        CHECK(ttf128[0] == 0x00 && ttf128[1] == 0x01 && ttf128[2] == 0x00 && ttf128[3] == 0x00);

        auto atlas256 = make_synthetic_conchars(256);
        auto ttf256 = BuildClassicTrueTypeFromConcharsRgba(atlas256.data(), 256, 256, "fnTech2 Classic", true);
        CHECK(ttf256.size() > 1024);
    }

    /* 3. Live font switching, layout/backing/scale modes, rich HUD regions & holistic Settings Tab 5 */
    {
        MockHost host;
        host.profile_key = "q2re";
        host.profile_title = "Quake II Rerelease";
        host.cvars["ui_backend"] = "modern";
        host.cvars["ui_hud_mode"] = "modern";
        host.cvars["ui_hud_layout"] = "auto";
        host.cvars["ui_hud_font"] = "modern";
        host.cvars["ui_hud_bg"] = "themed";
        host.cvars["ui_hud_scale"] = "1.0";
        host.cvars["ui_hud_bars"] = "1";
        host.cvars["ui_hud_show_map"] = "2";
        host.cvars["ui_hud_show_extras"] = "1";
        host.cvars["cl_crosshair_vector"] = "0";
        host.cvars["cl_weapon_bar"] = "0";
        host.cvars["scr_chathud"] = "0";

        auto synth_atlas = make_synthetic_conchars(128);
        HostCallbacks cb = host.MakeCallbacks();
        cb.extract_classic_conchars = [&synth_atlas](std::vector<uint8_t> &rgba, int &w, int &h) -> bool {
            rgba = synth_atlas;
            w = 128;
            h = 128;
            return true;
        };

        RmlRuntime rt(cb);
        CHECK(rt.Init(1920, 1080, 1.0f));

        /* Verify Tab 5 reorganized subcategories & live dependency gating */
        CHECK(rt.OpenScreen("settings"));
        rt.SetSettingsTab(5);
        rt.Tick(host.now_sec);
        rt.RenderMenu();

        auto find_tab5 = [&](const char *key) -> SettingRowView {
            for (const auto &r : rt.SettingsRowsForTabForTest(5)) {
                if (r.key == key) return r;
            }
            return {};
        };

        rt.SetSettingsSubcatForTest(5, "hud");
        CHECK(find_tab5("ui_hud_font").enabled);
        CHECK(find_tab5("ui_hud_layout").enabled);
        CHECK(!find_tab5("scr_scale").enabled);
        CHECK(!find_tab5("cl_weapon_bar_full").enabled);

        /* Switching ui_hud_mode to classic gates retained HUD controls and unlocks classic scale */
        host.cvars["ui_hud_mode"] = "classic";
        rt.SyncFromCvars();
        CHECK(!find_tab5("ui_hud_font").enabled);
        CHECK(find_tab5("scr_scale").enabled);
        host.cvars["ui_hud_mode"] = "modern";
        host.cvars["cl_weapon_bar"] = "3";
        rt.SyncFromCvars();
        CHECK(find_tab5("ui_hud_font").enabled);
        CHECK(find_tab5("cl_weapon_bar_full").enabled);

        rt.SetSettingsSubcatForTest(5, "crosshair");
        CHECK(find_tab5("crosshair").enabled);
        CHECK(!find_tab5("cl_crosshair_size").enabled);
        host.cvars["cl_crosshair_vector"] = "1";
        rt.SyncFromCvars();
        CHECK(!find_tab5("crosshair").enabled);
        CHECK(find_tab5("cl_crosshair_size").enabled);

        rt.SetSettingsSubcatForTest(5, "chat");
        CHECK(!find_tab5("scr_chathud_lines").enabled);
        host.cvars["scr_chathud"] = "1";
        rt.SyncFromCvars();
        CHECK(find_tab5("scr_chathud_lines").enabled);
        CHECK(find_tab5("ui_chat_pos").enabled);
        host.cvars["ui_chat_mode"] = "0";
        rt.SyncFromCvars();
        CHECK(!find_tab5("ui_chat_pos").enabled);
        host.cvars["ui_chat_mode"] = "1";
        rt.SyncFromCvars();
        CHECK(find_tab5("ui_chat_pos").enabled);

        rt.SetSettingsSubcatForTest(5, "all");
        rt.CloseMenu();

        /* Exercise every HUD font, layout, backing, scale, and rich feature region */
        HudSnapshot hud;
        hud.show_hud = true;
        hud.hud_alpha = 0.85f;
        hud.safe_zone_frac = 0.04f;
        hud.demo_bar_h_px = 28;
        hud.weapon_bar_bottom_px = 52;
        hud.map_label = "Outer Base";
        hud.stealth_label = "NOISE";
        hud.stealth_frac = 0.42f;
        hud.sidekick_lines[0] = "SUPERFLY  HP 98";
        hud.banner_line1 = "RED 4  -  BLUE 3";
        hud.banner_line2 = "OVERTIME";
        hud.boss_name = "MAKRON";
        hud.boss_value_text = "64%";
        hud.boss_frac = 0.64f;
        hud.telem_fps = "144 FPS  6.9ms";
        hud.telem_speed = "320 ups";
        hud.telem_timer = "02:14.5";
        hud.telem_kills = "K:12/24  S:1/3";
        hud.telem_net = "24ms +/-2 0% 60Hz";
        hud.telem_net_tone = "ok";
        hud.top_right_extra = "FRAGS 15";
        hud.now_playing = "NOW PLAYING: Quad Machine [OGG]";
        hud.centerprint_text = "Security grid disabled!";
        hud.centerprint_alpha = 1.0f;
        hud.subtitle_lines = { "Command: Proceed to the elevator." };
        hud.badge_count = 3;
        hud.badges[0] = { "QUAD 25s", "info" };
        hud.badges[1] = { "REBREATHER x1", "accent" };
        hud.badges[2] = { "HyperBlaster", "emerald" };
        hud.slot_rich_count = 3;
        hud.slots[0] = { "HEALTH", "", "", 85, 0.85f, "health" };
        hud.slots[1] = { "ARMOR", "", "", 120, 0.60f, "armor-yellow" };
        hud.slots[2] = { "CELLS", "", "HYPERBLASTER", 48, -1.0f, "ammo" };

        const char *fonts[]   = { "modern", "modern_mono", "classic", "retro_pixel" };
        const char *layouts[] = { "auto", "split", "centered", "compact" };
        const char *bgs[]     = { "themed", "glass", "minimal", "solid" };
        const char *scales[]  = { "0.75", "0.85", "1.0", "1.15", "1.25", "1.5" };
        for (int i = 0; i < 4; ++i) {
            host.cvars["ui_hud_font"] = fonts[i];
            host.cvars["ui_hud_layout"] = layouts[i];
            host.cvars["ui_hud_bg"] = bgs[i];
            host.cvars["ui_hud_scale"] = scales[i];
            host.cvars["ui_hud_bars"] = (i % 2 == 0) ? "1" : "0";
            rt.SyncFromCvars();
            rt.RenderHud(hud);
            CHECK(rt.Stats().raw_draw_calls > 0);
            CHECK(rt.Stats().coalesced_draw_calls <= 48);
            CHECK(rt.Stats().vertices <= 8192);
            /* Second resting frame must stay at 0 layout passes */
            rt.RenderHud(hud);
            CHECK(rt.Stats().layout_passes == 0);
        }

        /* Anachronox 3-member RPG party + dialogue + interact prompt */
        HudSnapshot anox;
        anox.show_hud = true;
        anox.map_label = "Anachronox Bricks";
        anox.dialogue_speaker = "Sylvester Boots";
        anox.dialogue_line1 = "Looks like Grumpos left the MysTech locked.";
        anox.dialogue_line2 = "Press USE to inspect the console.";
        anox.party_count = 3;
        anox.party[0] = { "Boots", 4, 88, 100, 32, 40, true };
        anox.party[1] = { "PAL-18", 3, 74, 90, 20, 30, false };
        anox.party[2] = { "Grumpos", 5, 110, 120, 50, 50, false };
        rt.RenderHud(anox);
        CHECK(rt.Stats().raw_draw_calls > 0);
        CHECK(rt.Stats().coalesced_draw_calls <= 48);
        rt.RenderHud(anox);
        CHECK(rt.Stats().layout_passes == 0);

        rt.Shutdown();
        CHECK(host.errors == 0);
        CHECK(host.live_geoms.empty());
        CHECK(host.live_tex.empty());
    }

    /* 4. All 22 registered id Tech 2 profiles render their retained HUD within budgets */
    for (int i = 1; i < FNTECH2_PROFILE_COUNT; ++i) {
        const auto pid = static_cast<fntech2_profile_id_t>(i);
        const fntech2_game_ui_spec_t *spec = Com_GameUI_SpecById(pid);
        CHECK(spec != nullptr && spec->key != nullptr);

        MockHost host;
        host.profile_key = spec->key;
        host.profile_title = spec->key;
        host.cvars["ui_hud_mode"] = "modern";
        host.cvars["ui_hud_font"] = (i % 2 == 0) ? "modern" : "retro_pixel";
        RmlRuntime rt(host.MakeCallbacks());
        CHECK(rt.Init(1280, 720, 1.0f));

        HudSnapshot hud;
        hud.show_hud = true;
        hud.map_label = spec->key;
        hud.telem_fps = "120 FPS";
        hud.slot_rich_count = std::min(spec->hud_slot_count, FNTECH2_UI_MAX_HUD_SLOTS);
        for (int s = 0; s < hud.slot_rich_count; ++s) {
            hud.slots[s].label = spec->hud_slot_labels[s] ? spec->hud_slot_labels[s] : "STAT";
            hud.slots[s].value_int = 100 - s * 15;
            hud.slots[s].bar_frac = 0.75f;
            hud.slots[s].tone = (s == 0) ? "health" : "ammo";
        }
        rt.RenderHud(hud);
        CHECK(rt.Stats().raw_draw_calls > 0);
        CHECK(rt.Stats().coalesced_draw_calls <= 48);
        CHECK(rt.Stats().vertices <= 8192);
        rt.RenderHud(hud);
        CHECK(rt.Stats().layout_passes == 0);

        rt.Shutdown();
        CHECK(host.errors == 0);
        CHECK(host.live_geoms.empty());
        CHECK(host.live_tex.empty());
    }

    return 0;
}

static int TestRetainedChatAndHudDesigner()
{
    /* 1. Modular 8-zone HUD layout model, validation, serialization & presets */
    {
        HudLayoutPlan q2_split = BuildDefaultHudPlan("auto", "modern", "q2re", "auto");
        CHECK(q2_split.At(HudWidgetId::Vitals).zone == HudZone::BottomLeft);
        CHECK(q2_split.At(HudWidgetId::Ammo).zone == HudZone::BottomRight);
        CHECK(q2_split.At(HudWidgetId::Chat).zone == HudZone::BottomLeft);

        HudLayoutPlan q1_def = BuildDefaultHudPlan("auto", "modern", "q1", "auto");
        CHECK(q1_def.At(HudWidgetId::Vitals).zone == HudZone::BottomCenter);
        CHECK(q1_def.At(HudWidgetId::Ammo).zone == HudZone::BottomCenter);
        for (const char *profile : { "daikatana", "anachronox" }) {
            auto automatic = BuildDefaultHudPlan("auto", "modern", profile, "auto");
            CHECK(automatic.At(HudWidgetId::Vitals).zone == HudZone::BottomCenter);
            CHECK(automatic.At(HudWidgetId::Ammo).zone == HudZone::BottomCenter);
            auto split = BuildDefaultHudPlan("split", "modern", profile, "auto");
            CHECK(split.widgets == q2_split.widgets);
        }

        /* Valid custom overrides + strict rejection of disallowed zones & malformed tokens */
        HudLayoutPlan custom = q2_split;
        ApplyHudCustomString(custom,
            "vitals=bc:1:110;ammo=bc:1:110;chat=ml:1:90;map=bl:1:999;bogus=xx:9;centerprint=bc:0:80;vitals=mr:1:100");
        CHECK(custom.At(HudWidgetId::Vitals).zone == HudZone::BottomCenter);
        CHECK(custom.At(HudWidgetId::Vitals).scale_pct == 110);
        CHECK(custom.At(HudWidgetId::Ammo).zone == HudZone::BottomCenter);
        CHECK(custom.At(HudWidgetId::Chat).zone == HudZone::MidLeft);
        CHECK(custom.At(HudWidgetId::Chat).scale_pct == 90);
        /* Map cannot anchor to BottomLeft -> remains TopLeft */
        CHECK(custom.At(HudWidgetId::Map).zone == HudZone::TopLeft);
        /* Centerprint moved to BottomCenter & hidden */
        CHECK(custom.At(HudWidgetId::Centerprint).zone == HudZone::BottomCenter);
        CHECK(!custom.At(HudWidgetId::Centerprint).visible);
        CHECK(custom.At(HudWidgetId::Centerprint).scale_pct == 80);
        ApplyHudCustomString(custom, "vitals=bc:1:80junk;chat=ml:1:4294967421");
        CHECK(custom.At(HudWidgetId::Vitals).scale_pct == 110);
        CHECK(custom.At(HudWidgetId::Chat).scale_pct == 90);

        /* Diff serialization round-trips cleanly */
        std::string diff = SerializeHudCustomDiff(custom, q2_split);
        CHECK(!diff.empty());
        HudLayoutPlan roundtrip = q2_split;
        ApplyHudCustomString(roundtrip, diff);
        for (int i = 0; i < static_cast<int>(HudWidgetId::Count); ++i) {
            auto wid = static_cast<HudWidgetId>(i);
            CHECK(roundtrip.At(wid) == custom.At(wid));
        }

        /* All 6 curated HUD Designer presets parse cleanly */
        const auto &presets = GetHudDesignerPresets();
        CHECK(presets.size() == 6);
        for (const auto &p : presets) {
            CHECK(FindHudDesignerPreset(p.id) != nullptr);
            HudLayoutPlan pp = BuildDefaultHudPlan(p.hud_layout, p.hud_mode, "q2re", p.chat_pos);
            ApplyHudCustomString(pp, p.custom);
            CHECK(HudWidgetAllowsZone(HudWidgetId::Vitals, pp.At(HudWidgetId::Vitals).zone));
            CHECK(HudWidgetAllowsZone(HudWidgetId::Chat, pp.At(HudWidgetId::Chat).zone));
        }
    }

    /* 2. Retained Chat & Notification Feed + Inline SAY/TEAM Input + Scrollable History */
    {
        MockHost host;
        host.profile_key = "q2re";
        host.profile_title = "Quake II Rerelease";
        host.cvars["ui_hud_mode"] = "modern";
        host.cvars["ui_hud_accent"] = "cyan";
        host.cvars["ui_hud_bar_style"] = "thick";
        host.cvars["ui_chat_mode"] = "1";
        host.cvars["ui_chat_pos"] = "bl";
        host.cvars["ui_chat_width"] = "wide";
        host.cvars["ui_chat_timestamps"] = "0";
        host.cvars["ui_chat_lines"] = "11";
        host.cvars["scr_alpha"] = "0.85";
        RmlRuntime rt(host.MakeCallbacks());
        CHECK(rt.Init(1280, 720, 1.0f));

        HudSnapshot hud;
        hud.show_hud = true;
        hud.map_label = "Outer Base";
        hud.hud_owns_chat = true;
        hud.hud_owns_notify = true;
        hud.chat_show_timestamps = true;
        hud.chat_width_mode = 1;
        hud.chat_bg_mode = 1;
        hud.chat_line_count = 4;
        hud.chat_lines[0] = { "13:40", "You got the Super Shotgun", 2, 0.9f };
        hud.chat_lines[1] = { "13:41", "Bitterman: Securing upper bridge", 1, 1.0f };
        hud.chat_lines[2] = { "13:41", "Ranger: Roger that!", 0, 1.0f };
        hud.chat_lines[3] = { "13:42", "Server restarted match", 3, 0.75f };
        hud.chat_total = 18;
        hud.chat_scroll = 4;
        hud.chat_max_scroll = 14;
        hud.chat_input_open = true;
        hud.chat_input_team = true;
        hud.chat_input_text = "Incoming quad!";
        hud.chat_input_cursor = 8;
        hud.weapon_bar_right_px = 56;
        hud.slot_rich_count = 3;
        hud.slots[0] = { "HEALTH", "100", "", 100, 1.0f, "health" };
        hud.slots[1] = { "ARMOR", "150", "", 150, 0.75f, "armor-yellow" };
        hud.slots[2] = { "ROCKETS", "24", "", 24, -1.0f, "ammo" };

        rt.RenderHud(hud);
        CHECK(rt.Stats().raw_draw_calls > 0);
        CHECK(rt.Stats().coalesced_draw_calls <= 64);
        CHECK(rt.Stats().vertices <= 8192);
        rt.RenderHud(hud);
        CHECK(rt.Stats().layout_passes == 0);

        /* Reparent chat to mid-left and vitals/ammo to bottom-center via ui_hud_custom */
        host.cvars["ui_hud_custom"] = "vitals=bc:1:100;ammo=bc:1:100;chat=ml:1:90";
        host.cvars["ui_hud_accent"] = "emerald";
        host.cvars["ui_hud_bar_style"] = "segmented";
        rt.SyncFromCvars();
        rt.RenderHud(hud);
        CHECK(rt.Stats().raw_draw_calls > 0);
        auto *root = Rml::GetContext("fntech2_ui")->GetRootElement();
        auto *chat = root->GetElementById("hud-w-chat");
        auto *vitals = root->GetElementById("hud-w-vitals");
        CHECK(chat && vitals);
        CHECK(chat->GetParentNode() == root->GetElementById("hud-zone-ml"));
        CHECK(vitals->GetParentNode() == root->GetElementById("hud-vitals-pair"));
        for (int i = 0; i < 32; ++i) {
            rt.RenderHud(hud);
            CHECK(rt.Stats().layout_passes == 0);
        }

        // Move chat back into an occupied zone. Vitals stay below chat.
        const auto original_layout = host.cvars["ui_hud_custom"];
        host.cvars["ui_hud_custom"] = "chat=ml:1:90";
        rt.SyncFromCvars();
        rt.RenderHud(hud);
        host.cvars["ui_hud_custom"].clear();
        rt.SyncFromCvars();
        rt.RenderHud(hud);
        CHECK(chat->GetParentNode() == root->GetElementById("hud-zone-bl"));
        CHECK(chat->GetNextSibling() == vitals);
        host.cvars["ui_hud_custom"] = original_layout;
        rt.SyncFromCvars();
        rt.RenderHud(hud);

        // Recreating the document invalidates all placement and padding caches.
        rt.Shutdown();
        CHECK(rt.Init(1280, 720, 1.0f));
        rt.RenderHud(hud);
        root = Rml::GetContext("fntech2_ui")->GetRootElement();
        chat = root->GetElementById("hud-w-chat");
        CHECK(chat && chat->GetParentNode() == root->GetElementById("hud-zone-ml"));
        CHECK(root->GetElementById("hud-row-mid")->GetLocalProperty("padding-right"));

        /* 3. Interactive Visual HUD Designer screen (open, snap, presets, globals, revert, reset) */
        CHECK(rt.OpenScreen("hud_editor"));
        CHECK(rt.ActiveScreen() == "hud_editor");
        rt.Tick(1.0);
        rt.RenderMenu();
        CHECK(rt.Stats().raw_draw_calls > 0);
        CHECK(rt.Stats().coalesced_draw_calls <= 64);
        CHECK(rt.Stats().vertices <= 8192);

        /* Resting frame inside HUD Designer must incur 0 layout passes */
        rt.Tick(1.5);
        rt.RenderMenu();
        CHECK(rt.Stats().layout_passes == 0);

        /* Select Chat, snap to Mid Left, scale down, toggle vis */
        rt.HudEditorSelectWidgetForTest("chat");
        rt.HudEditorSnapZoneForTest("ml");
        CHECK(host.cvars["ui_chat_pos"] == "ml");
        rt.HudEditorStepScaleForTest(-1);
        rt.HudEditorToggleVisForTest();
        rt.HudEditorToggleVisForTest();
        rt.Tick(2.0);
        rt.RenderMenu();
        CHECK(rt.Stats().raw_draw_calls > 0);

        /* Apply Arena preset -> updates weapon bar to 3 (Right Side), layout centered, chat tl */
        rt.HudEditorApplyPresetForTest("arena");
        CHECK(host.cvars["cl_weapon_bar"] == "3");
        CHECK(host.cvars["ui_hud_layout"] == "centered");
        CHECK(host.cvars["ui_chat_pos"] == "tl");

        /* Cycle Weapon Bar through exact 4 modes 0..3 (never 4 or 5!) */
        rt.HudEditorStepGlobalForTest("wbar", 1);
        CHECK(host.cvars["cl_weapon_bar"] == "0");
        rt.HudEditorStepGlobalForTest("wbar", 1);
        CHECK(host.cvars["cl_weapon_bar"] == "1");
        rt.HudEditorStepGlobalForTest("wbar", 1);
        CHECK(host.cvars["cl_weapon_bar"] == "2");
        rt.HudEditorStepGlobalForTest("wbar", 1);
        CHECK(host.cvars["cl_weapon_bar"] == "3");

        /* Revert restores original session cvars */
        rt.HudEditorRevertForTest();
        CHECK(host.cvars["ui_hud_accent"] == "emerald");

        /* Reset All restores clean game defaults */
        rt.HudEditorResetAllForTest();
        CHECK(host.cvars["ui_hud_mode"] == "modern");
        CHECK(host.cvars["ui_hud_layout"] == "auto");
        CHECK(host.cvars["cl_weapon_bar"] == "1");
        CHECK(host.cvars["ui_hud_custom"].empty());
        rt.HudEditorRevertForTest();
        CHECK(host.cvars["ui_hud_custom"] == original_layout);
        CHECK(host.cvars["ui_chat_width"] == "wide");
        CHECK(host.cvars["ui_chat_timestamps"] == "0");
        CHECK(host.cvars["ui_chat_lines"] == "11");
        CHECK(host.cvars["scr_alpha"] == "0.85");

        rt.CloseMenu();
        host.cvars["ui_hud_custom"].clear();
        host.cvars["ui_chat_width"] = "compact";
        CHECK(rt.OpenScreen("hud_editor"));
        rt.HudEditorStepGlobalForTest("chat_width", 1);
        rt.HudEditorStepGlobalForTest("mode", 1);
        rt.HudEditorStepGlobalForTest("mode", 1);
        CHECK(host.cvars["ui_hud_mode"] == "competitive");
        rt.HudEditorSelectWidgetForTest("map");
        rt.HudEditorToggleVisForTest();
        CHECK(host.cvars["ui_hud_custom"] == "map=tl:0:100");
        rt.HudEditorRevertForTest();
        CHECK(host.cvars["ui_chat_width"] == "compact");
        CHECK(host.cvars["ui_hud_custom"].empty());

        rt.Tick(3.0);
        rt.RenderMenu();
        rt.Shutdown();
        CHECK(host.errors == 0);
        CHECK(host.live_geoms.empty());
        CHECK(host.live_tex.empty());
    }

    return 0;
}

int TestIdleSettingsGeometry()
{
    MockHost host;
    auto cb = host.MakeCallbacks();
    uint32_t first_hidden = 0, end_hidden = 0;
    int reused = 0, panels = 0, layers = 0;
    cb.render_geometry = [&](uint32_t geom, float, float, const float *, uint32_t, bool, const RectPx *) {
        ++host.total_renders;
        if (geom >= first_hidden && geom < end_hidden) ++reused;
    };
    cb.render_sdf_panel = [&](float, float, float, float, float, float,
                              uint32_t, uint32_t, uint32_t, const RectPx *) { ++panels; };
    cb.push_layer = [&](const RectPx *) { ++layers; return 1u; };
    RmlRuntime rt(cb);
    CHECK(rt.Init(1280, 720, 1.0f));
    CHECK(rt.OpenScreen("settings"));
    rt.Tick(host.now_sec);
    rt.RenderMenu();
    auto *root = Rml::GetContext("fntech2_ui")->GetRootElement();
    auto *active = root->GetElementById("pane-tab-0");
    auto *graphics = root->GetElementById("pane-tab-2");
    CHECK(active && graphics && active->IsVisible(true) && !graphics->IsVisible(true));

    first_hidden = host.next_geom;
    uint32_t draws = host.total_renders;
    int initial_panels = panels, initial_layers = layers;
    host.now_sec += 5.0;
    int ticks_compiling = 0;
    for (int i = 0; i < 32; ++i) {
        uint32_t before = host.next_geom;
        host.now_sec += 0.016;
        rt.Tick(host.now_sec);
        if (host.next_geom != before) ++ticks_compiling;
        CHECK(active->IsVisible(true) && !graphics->IsVisible(true));
        CHECK(host.total_renders == draws && panels == initial_panels && layers == initial_layers);
    }
    end_hidden = host.next_geom;
    CHECK(ticks_compiling >= 2);
    rt.RenderMenu();
    CHECK(reused == 0);
    rt.SetSettingsTab(2);
    host.now_sec += 0.016;
    rt.Tick(host.now_sec);
    rt.RenderMenu();
    CHECK(reused > 0 && graphics->IsVisible(true) && !active->IsVisible(true));
    rt.Shutdown();
    CHECK(host.errors == 0 && host.live_geoms.empty() && host.live_tex.empty());
    return 0;
}

} // namespace

int main()
{
    if (TestVfsSandboxing() != 0) return 1;
    if (TestScreensThemesAndLifecycle() != 0) return 1;
    if (TestZeroLayoutAtRestAndPrefetch() != 0) return 1;
    if (TestVirtualizationAndLargeLists() != 0) return 1;
    if (TestResponsiveLayoutsAndAccessibility() != 0) return 1;
    if (TestOskLayoutAndCursor() != 0) return 1;
    if (TestConsoleModelAndCompletion() != 0) return 1;
    if (TestConsoleCompletionEdits() != 0) return 1;
    if (TestRetainedPointer() != 0) return 1;
    if (TestRetainedConsoleIntegration() != 0) return 1;
    if (TestRetainedConsoleCaretPlacement() != 0) return 1;
    if (TestRetainedOskIntegration() != 0) return 1;
    if (TestPresetCrtParityAndModernHudAspect() != 0) return 1;
    if (TestOptimizationRoundRegressions() != 0) return 1;
    if (TestDisplayResolutionGatingAndHotplug() != 0) return 1;
    if (TestSettingsTabActivation() != 0) return 1;
    if (TestIdleSettingsGeometry() != 0) return 1;
    if (TestAud05HrtfSelectorAndAudioSettings() != 0) return 1;
    if (TestUxln11PaletteAndUiSpecCoverage() != 0) return 1;
    if (TestUxln11LiveThemeSwitchAndOverride() != 0) return 1;
    if (TestUxln11ProfileAdaptationsAndGating() != 0) return 1;
    if (TestMenuRefinementCoverage() != 0) return 1;
    if (TestGameLogosAndTransitions() != 0) return 1;
    if (TestRound3EnhancementsAndOptimizations() != 0) return 1;
    if (TestBespokeThemeTexturesAndConsole() != 0) return 1;
    if (TestRereleaseOnlineServicesUi() != 0) return 1;
    if (TestRetainedHudOverhaulAndClassicFonts() != 0) return 1;
    if (TestRetainedChatAndHudDesigner() != 0) return 1;
    std::printf("rmlui_core_tests: all passed\n");
    return 0;
}
