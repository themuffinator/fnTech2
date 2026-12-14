/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "rml_runtime.hpp"

#include <RmlUi/Core/Input.h>

#include <chrono>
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
        cb.get_gamepad_telemetry = [](GamepadTelemetry &t) {
            t.connected = true;
            t.connected_count = 2;
            t.active_index = 0;
            t.active_name = "DualSense Wireless Controller";
            t.prompt_family = "playstation";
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
    RmlRuntime rt(host.MakeCallbacks());
    CHECK(rt.Init(1920, 1080, 1.0f));
    CHECK(rt.OpenScreen("title"));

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

    /* After prefetch finishes, resting again stays at 0 layout passes */
    rt.Tick(host.now_sec + 0.016);
    CHECK(rt.Stats().layout_passes == 0);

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

} // namespace

int main()
{
    if (TestVfsSandboxing() != 0) return 1;
    if (TestScreensThemesAndLifecycle() != 0) return 1;
    if (TestZeroLayoutAtRestAndPrefetch() != 0) return 1;
    if (TestVirtualizationAndLargeLists() != 0) return 1;
    if (TestResponsiveLayoutsAndAccessibility() != 0) return 1;
    std::printf("rmlui_core_tests: all passed\n");
    return 0;
}
