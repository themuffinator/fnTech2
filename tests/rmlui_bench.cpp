/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * Headless RmlUi Modern UI benchmark (UXLN-06).
 * Measures cold/warm page opens, resting frame CPU (zero-layout-at-rest),
 * active scrolling/filtering CPU, raw vs coalesced draw calls, and vertex counts
 * across 720p, 1080p, 1440p, and 4K, enforcing Section 6.2 budgets.
 */

#include "rml_runtime.hpp"

#include <RmlUi/Core.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace fntech2::ui;
using Clock = std::chrono::steady_clock;

double NowSec()
{
    static const auto kStart = Clock::now();
    return std::chrono::duration<double>(Clock::now() - kStart).count();
}

double Percentile(std::vector<double> v, double p)
{
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    size_t idx = (size_t)((p / 100.0) * (double)(v.size() - 1));
    return v[std::min(idx, v.size() - 1)];
}

struct BenchHost {
    std::unordered_map<std::string, std::string> cvars;
    uint32_t next_geom = 1;
    uint32_t next_tex = 1;
    int errors = 0;

    HostCallbacks MakeCallbacks()
    {
        HostCallbacks cb;
        cb.get_time_sec = []() { return NowSec(); };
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
        cb.get_profile_key = []() { return std::string("q2re"); };
        cb.get_profile_title = []() { return std::string("Quake II Rerelease"); };
        cb.get_renderer_name = []() { return std::string("vulkan"); };
        cb.get_version_string = []() { return std::string("0.1.0-bench"); };
        cb.get_active_game_dir = []() { return std::string("baseq2"); };
        cb.is_in_game = []() { return false; };
        cb.vulkan_compiled = []() { return true; };
        cb.compile_geometry = [this](const Vertex2D *, uint32_t, const uint32_t *, uint32_t) {
            return next_geom++;
        };
        cb.render_geometry = [](uint32_t, float, float, const float *, uint32_t, bool, const RectPx *) {};
        cb.release_geometry = [](uint32_t) {};
        cb.create_texture = [this](const uint8_t *, int, int) { return next_tex++; };
        cb.load_texture = [this](const std::string &, int &w, int &h) {
            w = 64; h = 64; return next_tex++;
        };
        cb.release_texture = [](uint32_t) {};
        cb.render_sdf_panel = [](float, float, float, float, float, float,
                                 uint32_t, uint32_t, uint32_t, const RectPx *) {};
        cb.push_layer = [](const RectPx *) -> uint32_t { return 1u; };
        cb.composite_layer = [](uint32_t, uint32_t, bool, float, const RectPx *) {};
        cb.pop_layer = []() {};
        cb.queue_async_work = [](void (*fn)(void *), void *ctx) -> bool {
            if (fn) fn(ctx);
            return true;
        };
        cb.fetch_maps = []() {
            std::vector<MapItem> m;
            m.reserve(500);
            for (int i = 0; i < 500; ++i)
                m.push_back(MapItem{ "Campaign Level " + std::to_string(i), "map_" + std::to_string(i) });
            return m;
        };
        cb.fetch_saves = []() {
            return std::vector<SaveItem>{
                { "quick", "Outer Base (Quicksave)" },
                { "save0", "Installation" },
                { "save1", "Comm Center" },
            };
        };
        cb.fetch_demos = []() {
            std::vector<DemoItem> d;
            for (int i = 0; i < 120; ++i)
                d.push_back(DemoItem{ "match_" + std::to_string(i) + ".dm2", ".dm2" });
            return d;
        };
        cb.fetch_mods = []() {
            return std::vector<ModItem>{
                { "Base Game", "baseq2" },
                { "The Reckoning", "xatrix" },
                { "Ground Zero", "rogue" },
                { "Threewave CTF", "ctf" },
            };
        };
        cb.fetch_player_models = []() { return std::vector<std::string>{ "male", "female", "cyborg" }; };
        cb.fetch_player_skins = [](const std::string &) { return std::vector<std::string>{ "grunt", "viper" }; };
        return cb;
    }
};

struct ScreenResult {
    std::string screen;
    int width = 0;
    int height = 0;
    double cold_open_ms = 0.0;
    double warm_open_ms = 0.0;
    double rest_p50_ms = 0.0;
    double rest_p95_ms = 0.0;
    double active_p50_ms = 0.0;
    double active_p95_ms = 0.0;
    uint32_t rest_layout_passes = 0;
    uint32_t raw_draws = 0;
    uint32_t coalesced_draws = 0;
    uint32_t vertices = 0;
};

// Measure the DOM event path separately from the fixed-budget SetSettingsTab
// workload. This includes event dispatch, live setting queries and rendering.
bool BenchSettingsClicks(int width, int height)
{
    BenchHost host;
    RmlRuntime rt(host.MakeCallbacks());
    if (!rt.Init(width, height, width >= 3840 ? 2.0f : 1.0f)) return false;
    double tick = NowSec();
    for (const char *page : {"title", "settings"}) {
        if (!rt.OpenScreen(page)) return false;
        rt.Tick(tick);
        rt.RenderMenu();
        // Let the normal idle prefetcher finish before timing interaction.
        tick += 5.0;
        for (int i = 0; i < 12; ++i) rt.Tick(tick += 0.016);
        rt.RenderMenu();
    }

    auto *context = Rml::GetContext("fntech2_ui");
    if (!context) return false;
    constexpr int tabs = 7; // Same tab cycle as the standard benchmark.
    Rml::Element *buttons[tabs];
    for (int i = 0; i < tabs; ++i) {
        buttons[i] = context->GetRootElement()->GetElementById("tab-btn-" + std::to_string(i));
        if (!buttons[i]) return false;
    }

    std::vector<double> first, dispatch, full;
    for (int i = 1; i <= tabs * 20; ++i) {
        auto *button = buttons[i % tabs];
        double start = NowSec();
        button->Click();
        double clicked = NowSec();
        rt.Tick(tick += 0.016);
        rt.RenderMenu();
        double elapsed = (NowSec() - start) * 1000.0;
        if (!button->IsClassSet("active") || host.errors) return false;
        if (i <= tabs) {
            first.push_back(elapsed);
        } else {
            dispatch.push_back((clicked - start) * 1000.0);
            full.push_back(elapsed);
        }
    }
    std::printf("FNTECH2_SETTINGS_CLICKS_JSON {\"width\":%d,\"height\":%d,\"repeats\":%zu,"
                "\"first_p50_ms\":%.4f,\"dispatch_p50_ms\":%.4f,\"full_p50_ms\":%.4f,\"full_p95_ms\":%.4f}\n",
                width, height, full.size(), Percentile(first, 50), Percentile(dispatch, 50),
                Percentile(full, 50), Percentile(full, 95));
    rt.Shutdown();
    return !host.errors;
}

// Include all work through the first rendered frame. Timing only the cvar
// writes misses stylesheet, layout and geometry work done on the next tick.
bool BenchThemeSwitches(int width, int height)
{
    BenchHost host;
    RmlRuntime rt(host.MakeCallbacks());
    if (!rt.Init(width, height, width >= 3840 ? 2.0f : 1.0f)) return false;
    if (!rt.OpenScreen("title")) return false;
    double tick = NowSec();
    auto frame = [&]() {
        tick += 0.016;
        rt.Tick(tick);
        rt.RenderMenu();
    };
    frame();
    bool gothic = false, contrast = false;
    for (const char *mode : {"theme", "contrast", "combined_title"}) {
        std::vector<double> samples;
        for (int i = 0; i < 5; ++i) {
            if (!rt.OpenScreen("settings")) return false;
            // Include storage and key bindings. Finish on the appearance tab.
            for (int tab : {1, 2, 3, 4, 5, 7, 8, 6}) {
                rt.SetSettingsTab(tab);
                frame();
            }
            tick += 5;
            for (int idle = 0; idle < 24; ++idle) frame();
            double start = NowSec();
            if (std::strcmp(mode, "contrast") != 0) {
                gothic = !gothic;
                host.cvars["ui_theme"] = gothic ? "gothic" : "industrial";
                rt.SyncFromCvars();
            }
            if (std::strcmp(mode, "theme") != 0) {
                contrast = !contrast;
                host.cvars["ui_high_contrast"] = contrast ? "1" : "0";
                rt.SyncFromCvars();
            }
            if (std::strcmp(mode, "combined_title") == 0 && !rt.OpenScreen("title"))
                return false;
            frame();
            samples.push_back((NowSec() - start) * 1000.0);
            if (host.errors || rt.IsOpaque() != contrast || !rt.Stats().raw_draw_calls) return false;
        }
        std::printf("FNTECH2_THEME_SWITCH_JSON {\"width\":%d,\"height\":%d,\"mode\":\"%s\","
                    "\"samples\":%zu,\"p50_ms\":%.4f,\"max_ms\":%.4f}\n",
                    width, height, mode, samples.size(), Percentile(samples, 50), Percentile(samples, 100));
    }
    rt.Shutdown();
    return !host.errors;
}

} // namespace

int main(int argc, char **argv)
{
    struct Res { int w; int h; };
    const Res resolutions[] = {
        { 1280, 720 },
        { 1920, 1080 },
        { 2560, 1440 },
        { 3840, 2160 },
    };
    if (argc == 2 && std::strcmp(argv[1], "--settings-clicks") == 0) {
        for (const Res &res : resolutions) {
            if (!BenchSettingsClicks(res.w, res.h)) {
                std::fprintf(stderr, "Settings click benchmark failed at %dx%d\n", res.w, res.h);
                return 1;
            }
        }
        return 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "--theme-switches") == 0) {
        for (const Res &res : resolutions) {
            if (!BenchThemeSwitches(res.w, res.h)) {
                std::fprintf(stderr, "Theme switch benchmark failed at %dx%d\n", res.w, res.h);
                return 1;
            }
        }
        return 0;
    }
    const char *const screens[] = {
        "title", "settings", "campaigns", "multiplayer", "saves", "demos", "mods", "player"
    };

    bool all_budgets_ok = true;
    std::vector<ScreenResult> results;

    std::printf("%-12s %-10s %8s %8s %8s %8s %8s %8s %6s %5s %5s %6s\n",
                "Screen", "Res", "Cold(ms)", "Warm(ms)", "RestP50", "RestP95", "ActP50", "ActP95",
                "RestLP", "RawD", "CoalD", "Verts");

    for (const Res &res : resolutions) {
        BenchHost host;
        RmlRuntime rt(host.MakeCallbacks());
        if (!rt.Init(res.w, res.h, res.w >= 3840 ? 2.0f : 1.0f)) {
            std::fprintf(stderr, "Failed to init RmlRuntime at %dx%d\n", res.w, res.h);
            return 1;
        }

        /* Pre-seed 2,000 servers for stress testing multiplayer virtualization */
        for (int i = 0; i < 2000; ++i) {
            ServerItem s;
            s.name = "fnTech2 Arena #" + std::to_string(i);
            s.map = (i % 3 == 0) ? "q2dm1" : "q2dm8";
            s.num_players = i % 16;
            s.max_players = 16;
            s.players = std::to_string(s.num_players) + "/16";
            s.address = "198.51.100." + std::to_string((i % 250) + 1) + ":" + std::to_string(27910 + (i / 250));
            s.ping = 10 + (i % 120);
            rt.AddOrUpdateServer(s);
        }

        for (const char *scr : screens) {
            ScreenResult r;
            r.screen = scr;
            r.width = res.w;
            r.height = res.h;

            /* Cold open */
            double t0 = NowSec();
            rt.OpenScreen(scr);
            rt.Tick(NowSec());
            rt.RenderMenu();
            r.cold_open_ms = (NowSec() - t0) * 1000.0;

            /* Warm open (switch away to title & back, or close & re-open) */
            rt.CloseMenu();
            double tw0 = NowSec();
            rt.OpenScreen(scr);
            rt.Tick(NowSec());
            rt.RenderMenu();
            r.warm_open_ms = (NowSec() - tw0) * 1000.0;

            /* Drain background prefetch so resting measurement isolates resting cost */
            double fake_idle = NowSec() + 5.0;
            for (int i = 0; i < 10; ++i) rt.Tick(fake_idle + i * 0.016);
            rt.Tick(fake_idle + 0.5);

            /* 240 resting frames (must have 0 layout passes) */
            std::vector<double> rest_samples;
            rest_samples.reserve(240);
            for (int f = 0; f < 240; ++f) {
                double fs = NowSec();
                rt.Tick(fake_idle + 1.0 + f * 0.001);
                r.rest_layout_passes += rt.Stats().layout_passes;
                rt.RenderMenu();
                rest_samples.push_back((NowSec() - fs) * 1000.0);
            }
            r.rest_p50_ms = Percentile(rest_samples, 50.0);
            r.rest_p95_ms = Percentile(rest_samples, 95.0);
            r.raw_draws = rt.Stats().raw_draw_calls;
            r.coalesced_draws = rt.Stats().coalesced_draw_calls;
            r.vertices = rt.Stats().vertices;

            /* 60 active scrolling/tab/filter frames */
            std::vector<double> active_samples;
            active_samples.reserve(60);
            for (int f = 0; f < 60; ++f) {
                double fs = NowSec();
                if (std::strcmp(scr, "settings") == 0) {
                    rt.SetSettingsTab(f % 7);
                } else if (std::strcmp(scr, "multiplayer") == 0) {
                    rt.ScrollList("servers", (f % 2 == 0) ? 14 : -7);
                } else if (std::strcmp(scr, "campaigns") == 0) {
                    rt.ScrollList("maps", 10);
                } else if (std::strcmp(scr, "demos") == 0) {
                    rt.ScrollList("demos", 5);
                } else {
                    rt.MarkDirty();
                }
                rt.Tick(NowSec());
                rt.RenderMenu();
                active_samples.push_back((NowSec() - fs) * 1000.0);
            }
            r.active_p50_ms = Percentile(active_samples, 50.0);
            r.active_p95_ms = Percentile(active_samples, 95.0);

            std::printf("%-12s %4dx%-5d %8.2f %8.2f %8.3f %8.3f %8.3f %8.3f %6u %5u %5u %6u\n",
                        r.screen.c_str(), r.width, r.height,
                        r.cold_open_ms, r.warm_open_ms, r.rest_p50_ms, r.rest_p95_ms,
                        r.active_p50_ms, r.active_p95_ms,
                        r.rest_layout_passes, r.raw_draws, r.coalesced_draws, r.vertices);

            /* Enforce ALL UXLN-06 Section 6.2 hard budgets */
            if (r.cold_open_ms > 16.0) {
                std::fprintf(stderr, "BUDGET FAIL: %s %dx%d cold open %.2f ms > 16.0 ms\n",
                             r.screen.c_str(), r.width, r.height, r.cold_open_ms);
                all_budgets_ok = false;
            }
            if (r.warm_open_ms > 8.0) {
                std::fprintf(stderr, "BUDGET FAIL: %s %dx%d warm open %.2f ms > 8.0 ms\n",
                             r.screen.c_str(), r.width, r.height, r.warm_open_ms);
                all_budgets_ok = false;
            }
            if (r.rest_layout_passes != 0) {
                std::fprintf(stderr, "BUDGET FAIL: %s %dx%d had %u resting layout passes (must be 0)\n",
                             r.screen.c_str(), r.width, r.height, r.rest_layout_passes);
                all_budgets_ok = false;
            }
            if (r.rest_p50_ms > 0.25) {
                std::fprintf(stderr, "BUDGET FAIL: %s %dx%d resting p50 %.3f ms > 0.25 ms\n",
                             r.screen.c_str(), r.width, r.height, r.rest_p50_ms);
                all_budgets_ok = false;
            }
            if (r.rest_p95_ms > 1.0) {
                std::fprintf(stderr, "BUDGET FAIL: %s %dx%d resting p95 %.3f ms > 1.0 ms\n",
                             r.screen.c_str(), r.width, r.height, r.rest_p95_ms);
                all_budgets_ok = false;
            }
            if (r.active_p50_ms > 1.0) {
                std::fprintf(stderr, "BUDGET FAIL: %s %dx%d active p50 %.3f ms > 1.0 ms\n",
                             r.screen.c_str(), r.width, r.height, r.active_p50_ms);
                all_budgets_ok = false;
            }
            if (r.active_p95_ms > 2.0) {
                std::fprintf(stderr, "BUDGET FAIL: %s %dx%d active p95 %.3f ms > 2.0 ms\n",
                             r.screen.c_str(), r.width, r.height, r.active_p95_ms);
                all_budgets_ok = false;
            }
            if (r.coalesced_draws > 64) {
                std::fprintf(stderr, "BUDGET FAIL: %s %dx%d coalesced draws %u > 64\n",
                             r.screen.c_str(), r.width, r.height, r.coalesced_draws);
                all_budgets_ok = false;
            }
            if (r.vertices > 8192) {
                std::fprintf(stderr, "BUDGET FAIL: %s %dx%d vertices %u > 8192\n",
                             r.screen.c_str(), r.width, r.height, r.vertices);
                all_budgets_ok = false;
            }
            results.push_back(r);
        }

        /* Modern HUD resting/changing benchmark */
        rt.CloseMenu();
        HudSnapshot hud;
        hud.health = 100; hud.armor = 75; hud.ammo = 42; hud.fps = 240;
        hud.map_label = "Outer Base"; hud.show_hud = true;
        rt.RenderHud(hud);

        std::vector<double> hud_rest;
        uint32_t hud_lp = 0;
        for (int f = 0; f < 240; ++f) {
            double fs = NowSec();
            rt.RenderHud(hud);
            hud_lp += rt.Stats().layout_passes;
            hud_rest.push_back((NowSec() - fs) * 1000.0);
        }
        double hud_p50 = Percentile(hud_rest, 50.0);
        double hud_p95 = Percentile(hud_rest, 95.0);
        std::printf("%-12s %4dx%-5d %8s %8s %8.3f %8.3f %8s %8s %6u %5u %5u %6u\n",
                    "hud", res.w, res.h, "-", "-", hud_p50, hud_p95, "-", "-",
                    hud_lp, rt.Stats().raw_draw_calls, rt.Stats().coalesced_draw_calls,
                    rt.Stats().vertices);
        if (hud_lp != 0 || rt.Stats().coalesced_draw_calls > 40 || hud_p50 > 0.30 || hud_p95 > 0.50) {
            std::fprintf(stderr, "BUDGET FAIL: hud %dx%d lp=%u draws=%u p50=%.3f p95=%.3f\n",
                         res.w, res.h, hud_lp, rt.Stats().coalesced_draw_calls, hud_p50, hud_p95);
            all_budgets_ok = false;
        }

        rt.Shutdown();
        if (host.errors != 0) all_budgets_ok = false;
    }

    double max_cold = 0.0, max_warm = 0.0, max_rest_p50 = 0.0, max_rest_p95 = 0.0;
    double max_act_p50 = 0.0, max_act_p95 = 0.0;
    uint32_t max_draws = 0, max_verts = 0;
    for (const auto &r : results) {
        max_cold = std::max(max_cold, r.cold_open_ms);
        max_warm = std::max(max_warm, r.warm_open_ms);
        max_rest_p50 = std::max(max_rest_p50, r.rest_p50_ms);
        max_rest_p95 = std::max(max_rest_p95, r.rest_p95_ms);
        max_act_p50 = std::max(max_act_p50, r.active_p50_ms);
        max_act_p95 = std::max(max_act_p95, r.active_p95_ms);
        max_draws = std::max(max_draws, r.coalesced_draws);
        max_verts = std::max(max_verts, r.vertices);
    }

    std::printf("FNTECH2_RMLUI_BENCH_JSON {\"screens_measured\":%zu,\"max_cold_open_ms\":%.3f,"
                "\"max_warm_open_ms\":%.3f,\"max_rest_p50_ms\":%.4f,\"max_rest_p95_ms\":%.4f,"
                "\"max_active_p50_ms\":%.4f,\"max_active_p95_ms\":%.4f,"
                "\"max_coalesced_draws\":%u,\"max_vertices\":%u,\"budgets_ok\":%s}\n",
                results.size(), max_cold, max_warm, max_rest_p50, max_rest_p95,
                max_act_p50, max_act_p95, max_draws, max_verts,
                all_budgets_ok ? "true" : "false");

    return all_budgets_ok ? 0 : 1;
}
