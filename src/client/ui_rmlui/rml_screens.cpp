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

#include "rml_runtime_internal.hpp"
#include "common/online_provider_api.h"

#include <RmlUi/Core/ElementUtilities.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fntech2::ui {

namespace {

// Element::GetElementById always starts at the document. Search only the
// generated row so populating a tab costs the same after other tabs warm up.
struct SettingsSlotElements {
    Rml::Element *row;

    SettingsSlotElements(Rml::Element *host, const std::string &id)
        : row(Rml::ElementUtilities::GetElementById(host, id)) {}

    Rml::Element *Find(const char *suffix) const
    {
        return row ? Rml::ElementUtilities::GetElementById(row, row->GetId() + suffix) : nullptr;
    }

    Rml::ElementText *Text(const char *suffix) const
    {
        return VirtualListSlot::EnsureTextChild(Find(suffix));
    }
};

struct Q1ColorSwatch {
    const char *name;
    const char *hex;
};

/* Classic 14-color Quake / QuakeWorld multiplayer tunic & trousers palette (0..13) */
constexpr Q1ColorSwatch kQ1Colors[14] = {
    { "0: Steel",     "#8b8b8b" },
    { "1: Sienna",    "#7a4b2b" },
    { "2: Slate",     "#4e5c78" },
    { "3: Olive",     "#4f6b32" },
    { "4: Crimson",   "#8c241c" },
    { "5: Ochre",     "#8e6c24" },
    { "6: Coral",     "#a85842" },
    { "7: Peach",     "#b88a72" },
    { "8: Lavender",  "#866494" },
    { "9: Mauve",     "#944668" },
    { "10: Tan",      "#9c8462" },
    { "11: Teal",     "#3b7a6c" },
    { "12: Gold",     "#c9a42c" },
    { "13: Royal",    "#2e52a0" },
};

std::string EscapeRmlText(const char *s)
{
    if (!s) return {};
    std::string out;
    out.reserve(std::strlen(s) + 8);
    for (const char *p = s; *p; ++p) {
        switch (*p) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default:  out.push_back(*p); break;
        }
    }
    return out;
}

std::string CardSummaryForPreset(const preset_desc_t *desc)
{
    if (!desc || !desc->description) return {};
    const char *s = desc->description;
    /* Strip redundant "<era/title>: " prefix because the card heading already names the preset. */
    if (const char *colon = std::strstr(s, ": ")) {
        if (colon - s <= 48 && colon[2] != '\0') {
            s = colon + 2;
        }
    }
    std::string out(s);
    if (!out.empty() && out[0] >= 'a' && out[0] <= 'z') {
        out[0] = static_cast<char>(out[0] - ('a' - 'A'));
    }
    /* Keep card copy concise (<= 78 chars) so all 14 preset cards fit within the 8192-vertex UI budget. */
    if (out.size() > 78) {
        size_t cut = out.rfind(' ', 75);
        if (cut == std::string::npos || cut < 40) cut = 75;
        auto trim_tail = [&]() {
            while (cut > 0 && (out[cut - 1] == ',' || out[cut - 1] == ' ' || out[cut - 1] == '.' || out[cut - 1] == '+'))
                --cut;
        };
        trim_tail();
        static const char *const kDangling[] = { " and", " or", " with", " without", " the", " for", " of", " to", " in" };
        bool stripped = true;
        while (stripped) {
            stripped = false;
            for (const char *w : kDangling) {
                size_t wl = std::strlen(w);
                if (cut > wl + 20 && std::memcmp(out.data() + cut - wl, w, wl) == 0) {
                    cut -= wl;
                    trim_tail();
                    stripped = true;
                    break;
                }
            }
        }
        out.resize(cut);
        out += ".";
    }
    return out;
}

bool MapLooksMultiplayer(const MapItem &m)
{
    if (!m.types.empty()) {
        if (ContainsIcase(m.types, "dm") || ContainsIcase(m.types, "ctf") ||
            ContainsIcase(m.types, "ffa") || ContainsIcase(m.types, "arena") ||
            ContainsIcase(m.types, "tourney") || ContainsIcase(m.types, "lms") ||
            ContainsIcase(m.types, "ra")) {
            return true;
        }
    }
    const std::string &b = m.bsp;
    const size_t slash = b.rfind('/');
    const char *base = (slash != std::string::npos) ? (b.c_str() + slash + 1) : b.c_str();
    const size_t blen = b.size() - ((slash != std::string::npos) ? (slash + 1) : 0);
    auto starts = [&](const char *p) {
        const size_t pl = std::strlen(p);
        return blen >= pl && EqualsIcase(base, pl, p, pl);
    };
    if (starts("q2dm") || starts("q2ctf") || starts("q2ra") ||
        starts("rdm") || starts("xdm") || starts("lmctf") ||
        starts("ctf") || starts("tdm") || starts("ffa") ||
        starts("tourney") || starts("arena") || starts("match") ||
        starts("dm_")) {
        return true;
    }
    if (blen >= 3 && (base[0] == 'd' || base[0] == 'D') &&
        (base[1] == 'm' || base[1] == 'M') &&
        (base[2] >= '0' && base[2] <= '9')) {
        return true;
    }
    return false;
}

bool MapMatchesModeFilter(const MapItem &m, const std::string &mode)
{
    if (mode.empty() || mode == "all") return true;
    const bool is_mp = MapLooksMultiplayer(m);
    if (mode == "mp") return is_mp;
    if (mode == "sp") {
        if (!is_mp) return true;
        return ContainsIcase(m.types, "sp") || ContainsIcase(m.types, "coop");
    }
    return true;
}

} // namespace

std::vector<std::pair<std::string, std::string>> RmlRuntime::Impl::ChoicesForSetting(
    const SettingDef &def, const std::string &cur) const
{
    std::vector<std::pair<std::string, std::string>> out;
    if (std::strcmp(def.key, "ui_theme") == 0) {
        return BuildThemeSettingChoices(cur);
    }
    if (std::strcmp(def.key, "al_device") == 0) {
        out.emplace_back("", "System Default");
        bool found_cur = cur.empty();
        for (const auto &dev : audio_devices) {
            if (dev.empty()) continue;
            out.emplace_back(dev, FormatAudioDeviceLabel(dev, 38));
            if (EqualsIcase(dev, cur))
                found_cur = true;
        }
        if (!found_cur) {
            out.emplace_back(cur, FormatAudioDeviceLabel(cur, 26) + " (Unplugged)");
        }
        return out;
    }
    if (std::strcmp(def.key, "s_alHrtfId") == 0) {
        out.emplace_back("", "Default (Auto)");
        bool found_cur = cur.empty();
        for (const auto &prof : hrtf_profiles) {
            if (prof.empty()) continue;
            std::string label = prof;
            if (label.size() > 38) label = label.substr(0, 35) + "...";
            out.emplace_back(prof, label);
            if (EqualsIcase(prof, cur))
                found_cur = true;
        }
        if (!found_cur) {
            std::string label = cur;
            if (label.size() > 28) label = label.substr(0, 25) + "...";
            out.emplace_back(cur, label + " (Custom)");
        }
        return out;
    }
    if (std::strcmp(def.key, "vid_resolution") == 0) {
        int fs_mode = std::atoi(EffectiveCvar("vid_fullscreen", "0").c_str());
        if (fs_mode == 1 || fs_mode < 0) {
            out.emplace_back("desktop", "Native Desktop");
            return out;
        }
        if (fs_mode >= 2) {
            out = ParseExclusiveModeList(GetCvar("vid_modelist", ""));
            if (out.empty()) {
                out.emplace_back(cur.empty() ? "2" : cur, "Desktop Default");
            }
            return out;
        }
        static const char *const kWinRes[] = {
            "640x480", "800x600", "1024x768", "1280x720", "1280x800",
            "1366x768", "1600x900", "1920x1080", "2560x1080",
            "2560x1440", "3440x1440", "3840x2160"
        };
        bool has_cur = false;
        int cur_w = 0, cur_h = 0;
        bool cur_valid = ParseWxH(cur, cur_w, cur_h);
        for (const char *r : kWinRes) {
            out.emplace_back(r, r);
            if (cur_valid && EqualsIcase(cur, r))
                has_cur = true;
        }
        if (cur_valid && !has_cur) {
            long long cur_area = static_cast<long long>(cur_w) * cur_h;
            auto pos = out.end();
            for (auto it = out.begin(); it != out.end(); ++it) {
                int w = 0, h = 0;
                if (ParseWxH(it->first, w, h)) {
                    long long area = static_cast<long long>(w) * h;
                    if (cur_area < area || (cur_area == area && cur_w < w)) {
                        pos = it;
                        break;
                    }
                }
            }
            out.insert(pos, { cur, cur });
        }
        return out;
    }
    if (std::strcmp(def.key, "vid_display") == 0) {
        if (displays.empty()) {
            out.emplace_back("0", "Display 1 (Primary)");
            return out;
        }
        for (const auto &d : displays) {
            char idx_buf[16];
            std::snprintf(idx_buf, sizeof(idx_buf), "%d", d.first);
            std::string label = d.second;
            if (label.size() > 38) label = label.substr(0, 35) + "...";
            out.emplace_back(idx_buf, label);
        }
        return out;
    }
    if (std::strcmp(def.key, "in_gamepadIndex") == 0) {
        if (gamepads.empty()) {
            out.emplace_back("0", "No Controller Detected");
            return out;
        }
        for (const auto &gp_entry : gamepads) {
            char idx_buf[16];
            std::snprintf(idx_buf, sizeof(idx_buf), "%d", gp_entry.first);
            std::string label = std::to_string(gp_entry.first + 1) + ": " + gp_entry.second;
            if (label.size() > 38) label = label.substr(0, 35) + "...";
            out.emplace_back(idx_buf, label);
        }
        return out;
    }
    out.reserve(def.choices.size());
    for (const auto &ch : def.choices) {
        out.emplace_back(ch.first, ch.second);
    }
    return out;
}

void RmlRuntime::Impl::RefreshDisplayList()
{
    if (host.fetch_displays) {
        displays = host.fetch_displays();
    }
}

void RmlRuntime::Impl::RefreshAudioStatus()
{
    if (host.fetch_audio_devices) {
        audio_devices = host.fetch_audio_devices();
    }
    if (host.fetch_hrtf_profiles) {
        hrtf_profiles = host.fetch_hrtf_profiles();
    }
    bool paused = false;
    std::string np = host.get_now_playing ? host.get_now_playing(paused) : std::string();
    if (np.empty()) {
        SetBound(now_playing_label, std::string("No track playing"), "now_playing_label");
        SetBound(now_playing_paused, false, "now_playing_paused");
    } else {
        std::string full = paused ? (np + " (Paused)") : np;
        SetBound(now_playing_label, full, "now_playing_label");
        SetBound(now_playing_paused, paused, "now_playing_paused");
    }
}

void RmlRuntime::Impl::RefreshGamepadStatus(bool refresh_devices)
{
    if (refresh_devices && host.fetch_gamepads) {
        gamepads = host.fetch_gamepads();
    }
    GamepadTelemetry t;
    if (!host.get_gamepad_telemetry || !host.get_gamepad_telemetry(t)) {
        return;
    }

    if (t.connected) {
        SetBound(gp_status_title, t.active_name, "gp_status_title");
        std::string caps = "Family: " + t.prompt_family + " | Pads: " + std::to_string(std::max(1, t.connected_count));
        if (t.handover_count > 0)
            caps += " | Handovers: " + std::to_string(t.handover_count);
        if (t.twin_echoes_ignored > 0)
            caps += " | Twins Filtered: " + std::to_string(t.twin_echoes_ignored);
        caps += t.has_gyro ? (t.has_accel ? " | IMU: Gyro+Accel" : " | IMU: Gyro") : " | IMU: None";
        if (t.has_trigger_rumble) caps += " | Impulse Triggers";
        SetBound(gp_status_meta, caps, "gp_status_meta");
        SetBound(gp_battery_pill, std::string("BAT: ") + t.battery_label, "gp_battery_pill");
    } else {
        SetBound(gp_status_title, std::string("No Controller Detected"), "gp_status_title");
        SetBound(gp_status_meta, std::string("Connect Xbox, DualSense, Switch Pro, or Steam Deck (USB/BT) for live motion, sticks, triggers & haptics."), "gp_status_meta");
        SetBound(gp_battery_pill, std::string("Disconnected"), "gp_battery_pill");
    }
    SetBound(gp_low_battery, t.low_battery_warning, "gp_low_battery");

    if (t.prompt_family == "playstation") {
        SetBound(gp_lbl_south, std::string("Cross"), "gp_lbl_south");
        SetBound(gp_lbl_east, std::string("Circle"), "gp_lbl_east");
        SetBound(gp_lbl_west, std::string("Square"), "gp_lbl_west");
        SetBound(gp_lbl_north, std::string("Tri"), "gp_lbl_north");
        SetBound(gp_lbl_lb, std::string("L1"), "gp_lbl_lb");
        SetBound(gp_lbl_rb, std::string("R1"), "gp_lbl_rb");
        SetBound(gp_lbl_lt, std::string("L2"), "gp_lbl_lt");
        SetBound(gp_lbl_rt, std::string("R2"), "gp_lbl_rt");
        SetBound(gp_lbl_back, std::string("Create"), "gp_lbl_back");
        SetBound(gp_lbl_start, std::string("Opts"), "gp_lbl_start");
    } else if (t.prompt_family == "nintendo") {
        SetBound(gp_lbl_south, std::string("B"), "gp_lbl_south");
        SetBound(gp_lbl_east, std::string("A"), "gp_lbl_east");
        SetBound(gp_lbl_west, std::string("Y"), "gp_lbl_west");
        SetBound(gp_lbl_north, std::string("X"), "gp_lbl_north");
        SetBound(gp_lbl_lb, std::string("L"), "gp_lbl_lb");
        SetBound(gp_lbl_rb, std::string("R"), "gp_lbl_rb");
        SetBound(gp_lbl_lt, std::string("ZL"), "gp_lbl_lt");
        SetBound(gp_lbl_rt, std::string("ZR"), "gp_lbl_rt");
        SetBound(gp_lbl_back, std::string("-"), "gp_lbl_back");
        SetBound(gp_lbl_start, std::string("+"), "gp_lbl_start");
    } else {
        SetBound(gp_lbl_south, std::string("A"), "gp_lbl_south");
        SetBound(gp_lbl_east, std::string("B"), "gp_lbl_east");
        SetBound(gp_lbl_west, std::string("X"), "gp_lbl_west");
        SetBound(gp_lbl_north, std::string("Y"), "gp_lbl_north");
        SetBound(gp_lbl_lb, std::string("LB"), "gp_lbl_lb");
        SetBound(gp_lbl_rb, std::string("RB"), "gp_lbl_rb");
        SetBound(gp_lbl_lt, std::string("LT"), "gp_lbl_lt");
        SetBound(gp_lbl_rt, std::string("RT"), "gp_lbl_rt");
        SetBound(gp_lbl_back, std::string("View"), "gp_lbl_back");
        SetBound(gp_lbl_start, std::string("Menu"), "gp_lbl_start");
    }

    auto fmt_dp = [](float v) -> std::string {
        char b[24];
        std::snprintf(b, sizeof(b), "%.1fdp", v);
        return std::string(b);
    };
    auto fmt_pct = [](float v) -> std::string {
        char b[24];
        std::snprintf(b, sizeof(b), "%.0f%%", std::clamp(v * 100.0f, 0.0f, 100.0f));
        return std::string(b);
    };

    const float arena = 92.0f;
    const float half = arena * 0.5f;
    float dz_l = std::clamp(t.deadzone_left, 0.0f, 0.90f);
    float dz_r = std::clamp(t.deadzone_right, 0.0f, 0.90f);
    float out_dz = std::clamp(t.outer_deadzone, 0.0f, 0.40f);
    float out_d = std::max(8.0f, (1.0f - out_dz) * arena);
    float dz_l_d = std::max(6.0f, dz_l * arena);
    float dz_r_d = std::max(6.0f, dz_r * arena);

    SetBound(gp_dz_l_pct, fmt_pct(dz_l), "gp_dz_l_pct");
    SetBound(gp_dz_r_pct, fmt_pct(dz_r), "gp_dz_r_pct");
    SetBound(gp_out_sz, fmt_dp(out_d), "gp_out_sz");
    SetBound(gp_out_off, fmt_dp((arena - out_d) * 0.5f), "gp_out_off");
    SetBound(gp_dz_l_sz, fmt_dp(dz_l_d), "gp_dz_l_sz");
    SetBound(gp_dz_l_off, fmt_dp((arena - dz_l_d) * 0.5f), "gp_dz_l_off");
    SetBound(gp_dz_r_sz, fmt_dp(dz_r_d), "gp_dz_r_sz");
    SetBound(gp_dz_r_off, fmt_dp((arena - dz_r_d) * 0.5f), "gp_dz_r_off");

    float lx = std::clamp(t.left_x, -1.0f, 1.0f);
    float ly = std::clamp(t.left_y, -1.0f, 1.0f);
    float rx = std::clamp(t.right_x, -1.0f, 1.0f);
    float ry = std::clamp(t.right_y, -1.0f, 1.0f);
    SetBound(gp_dot_lx, fmt_dp(half + lx * 40.0f - 5.0f), "gp_dot_lx");
    SetBound(gp_dot_ly, fmt_dp(half + ly * 40.0f - 5.0f), "gp_dot_ly");
    SetBound(gp_dot_rx, fmt_dp(half + rx * 40.0f - 5.0f), "gp_dot_rx");
    SetBound(gp_dot_ry, fmt_dp(half + ry * 40.0f - 5.0f), "gp_dot_ry");

    char buf[128];
    std::snprintf(buf, sizeof(buf), "(%+.2f, %+.2f)", lx, ly);
    SetBound(gp_l_coord, std::string(buf), "gp_l_coord");
    std::snprintf(buf, sizeof(buf), "(%+.2f, %+.2f)", rx, ry);
    SetBound(gp_r_coord, std::string(buf), "gp_r_coord");

    std::string lt_p = fmt_pct(t.left_trigger);
    std::string rt_p = fmt_pct(t.right_trigger);
    SetBound(gp_lt_pct, lt_p, "gp_lt_pct");
    SetBound(gp_rt_pct, rt_p, "gp_rt_pct");
    SetBound(gp_lt_width, lt_p, "gp_lt_width");
    SetBound(gp_rt_width, rt_p, "gp_rt_width");
    SetBound(gp_buttons_mask, static_cast<int>(t.buttons_mask & 0x7FFFFFFFu), "gp_buttons_mask");
    static const uint32_t kGpBtnBits[16] = {
        1u, 2u, 4u, 8u, 512u, 1024u, 128u, 256u,
        2048u, 4096u, 8192u, 16384u, 16u, 64u, 2097152u, 4194304u
    };
    for (int i = 0; i < 16; i++) {
        char bname[16];
        std::snprintf(bname, sizeof(bname), "gp_btn_%d", i);
        SetBound(gp_btn[i], (t.buttons_mask & kGpBtnBits[i]) != 0u, bname);
    }

    for (int i = 0; i < 16; i++) {
        float bar_h = std::clamp((t.gyro_trace[i] / 120.0f) * 28.0f, 2.0f, 28.0f);
        char var_name[16];
        std::snprintf(var_name, sizeof(var_name), "gp_gt_%d", i);
        SetBound(gp_gt[i], fmt_dp(bar_h), var_name);
    }

    std::snprintf(buf, sizeof(buf), "Sticks  L (%+.2f, %+.2f)   R (%+.2f, %+.2f)",
                  t.left_x, t.left_y, t.right_x, t.right_y);
    SetBound(gp_sticks_label, std::string(buf), "gp_sticks_label");

    if (t.has_gyro || std::fabs(t.gyro_yaw_dps) > 0.01f || std::fabs(t.gyro_pitch_dps) > 0.01f) {
        std::snprintf(buf, sizeof(buf), "Gyro  Yaw %+.1f deg/s   Pitch %+.1f deg/s",
                      t.gyro_yaw_dps, t.gyro_pitch_dps);
    } else {
        std::snprintf(buf, sizeof(buf), "Gyro  No IMU sensor active");
    }
    SetBound(gp_gyro_label, std::string(buf), "gp_gyro_label");

    if (t.gyro_calibrating) {
        std::snprintf(buf, sizeof(buf), "Calibration  Hold still... %.0f%% (%.2f deg/s)",
                      t.gyro_cal_progress * 100.0f, t.gyro_stability_dps);
    } else if (t.gyro_calibrated) {
        std::snprintf(buf, sizeof(buf), "Calibration  Locked (drift %.2f deg/s)",
                      t.gyro_stability_dps);
    } else {
        std::snprintf(buf, sizeof(buf), "Calibration  Auto-ready (stability %.2f deg/s)",
                      t.gyro_stability_dps);
    }
    SetBound(gp_cal_label, std::string(buf), "gp_cal_label");

    if (t.rumble_low > 0.01f || t.rumble_high > 0.01f || t.rumble_lt > 0.01f || t.rumble_rt > 0.01f) {
        std::snprintf(buf, sizeof(buf), "Haptics  Lo %.0f%%  Hi %.0f%%  Trig %.0f/%.0f%% (damp %.0f%%)",
                      t.rumble_low * 100.0f, t.rumble_high * 100.0f,
                      t.rumble_lt * 100.0f, t.rumble_rt * 100.0f,
                      t.rumble_dampen * 100.0f);
    } else {
        std::snprintf(buf, sizeof(buf), "Haptics  Idle (gyro dampen ready)");
    }
    SetBound(gp_rumble_label, std::string(buf), "gp_rumble_label");
}

void RmlRuntime::Impl::ResetAllSlotCaches()
{
    hud_editor = {};
    shell_slots.clear();
    anim_cleaners_bound.clear();
    suppress_next_slash_char = false;
    for (int i = 0; i < PRESET_COUNT; ++i) {
        settings_preset_cards[i] = nullptr;
    }
    active_preset_dom_idx = -1;

    for (size_t g = 0; g < kSettingsTabGroups; ++g) {
        for (auto &s : tab_setting_slots[g]) s = SettingSlotDom{};
        settings_pagers[g] = nullptr;
        settings_pager_lbls[g] = nullptr;
        settings_pager_cache[g].clear();
        settings_pager_vis[g] = false;
        tab_settings[g].clear();
        tab_populated[g] = false;
        tab_slots_inited[g] = false;
        tab_geometry_pending[g] = false;
        tab_offsets[g] = 0;
    }
    for (auto &b : settings_tab_btns) b = nullptr;
    for (auto &p : settings_panes) p = nullptr;
    active_settings_pane = -1;
    active_settings_btn = -1;
    for (auto &s : keybind_slots) s = KeyBindSlotDom{};
    keybind_pager = nullptr;
    keybind_pager_lbl = nullptr;
    keybind_pager_cache.clear();
    keybind_pager_vis = false;
    keybind_slots_inited = false;
    bind_capture_active = false;
    for (auto &s : episode_slots) s = EpisodeSlotDom{};
    for (auto &s : fav_slots) s = FavSlotDom{};
    for (auto &s : storage_slots) s = StorageSlotDom{};
    for (auto &s : map_slots) s = MapSlotDom{};
    for (auto &s : server_slots) s = ServerSlotDom{};
    for (auto &s : demo_slots) s = DemoSlotDom{};
    for (auto &s : save_slots) s = SaveSlotDom{};
    for (auto &s : mod_slots) s = ModSlotDom{};
    for (auto &s : online_lobby_slots) s = OnlineLobbySlotDom{};
    for (auto &s : online_member_slots) s = OnlineMemberSlotDom{};
    for (auto &s : online_friend_slots) s = OnlineFriendSlotDom{};
    for (auto &s : online_addon_slots) s = OnlineAddonSlotDom{};
    online_mp_slots_inited = false;
    online_addon_slots_inited = false;
    maps_list.ResetDom();
    servers_list.ResetDom();
    demos_list.ResetDom();
}

void RmlRuntime::Impl::ResetSlotBaselines()
{
    for (auto &s : map_slots) { s.base_title = -1.0f; s.base_bsp = -1.0f; s.base_types = -1.0f; }
    for (auto &s : server_slots) { s.base_name = -1.0f; s.base_map = -1.0f; s.base_players = -1.0f; s.base_ping = -1.0f; }
    for (auto &s : demo_slots) { s.base_name = -1.0f; s.base_ext = -1.0f; }
    maps_list.ResetBaselines();
    servers_list.ResetBaselines();
    demos_list.ResetBaselines();
}

void RmlRuntime::Impl::InitPresetCards(Rml::ElementDocument *doc)
{
    if (!doc) return;
    Rml::Element *host_el = doc->GetElementById("settings-preset-cards");
    if (!host_el) return;

    std::string html;
    html.reserve(PRESET_COUNT * 256);
    for (int i = 0; i < PRESET_COUNT; ++i) {
        const preset_desc_t *desc = Presets_GetDesc(static_cast<experience_preset_t>(i));
        if (!desc || !desc->key) continue;
        std::string summary = CardSummaryForPreset(desc);
        html += "<div id=\"spc_" + std::to_string(i) + "\" class=\"preset-card\" data-event-click=\"apply_preset('" +
                std::string(desc->key) + "')\">"
                "<div class=\"preset-name\">" + EscapeRmlText(desc->label) + "</div>"
                "<div class=\"preset-desc\">" + EscapeRmlText(summary.c_str()) + "</div>"
                "</div>";
    }
    host_el->SetInnerRML(html);
    for (int i = 0; i < PRESET_COUNT; ++i) {
        settings_preset_cards[i] = Rml::ElementUtilities::GetElementById(host_el, "spc_" + std::to_string(i));
    }
    active_preset_dom_idx = -1;
    SyncActivePresetVisuals();
}

void RmlRuntime::Impl::SyncActivePresetVisuals()
{
    experience_preset_t pid = Presets_FindByKey(preset_key.c_str());
    int target = (pid >= 0 && pid < PRESET_COUNT) ? static_cast<int>(pid) : static_cast<int>(PRESET_BALANCED);
    if (target == active_preset_dom_idx)
        return;

    for (int i = 0; i < PRESET_COUNT; ++i) {
        const bool is_act = (i == target);
        if (settings_preset_cards[i])
            settings_preset_cards[i]->SetClass("active", is_act);
    }
    active_preset_dom_idx = target;
}

void RmlRuntime::Impl::InitSettingSlotGroup(Rml::ElementDocument *doc, size_t group,
                                            const char *host_id, const char *pager_id,
                                            const char *pager_lbl_id)
{
    // Bound each lookup to the tab. Custom layouts may place the controls
    // elsewhere, so retain the original document-wide fallback.
    auto *pane = settings_panes[group ? group : kSettingsTotalTabs];
    auto find = [&](const char *id) {
        auto *el = pane ? Rml::ElementUtilities::GetElementById(pane, id) : nullptr;
        return el ? el : doc->GetElementById(id);
    };
    settings_pagers[group] = find(pager_id);
    settings_pager_lbls[group] = VirtualListSlot::EnsureTextChild(find(pager_lbl_id));
    settings_pager_vis[group] = settings_pagers[group] && !settings_pagers[group]->IsClassSet("hidden");
    settings_pager_cache[group].clear();

    Rml::Element *host_el = find(host_id);
    if (!host_el) return;
    std::string html;
    html.reserve(kMaxSettingSlots * 512);
    for (size_t i = 0; i < kMaxSettingSlots; ++i) {
        char buf[640];
        std::snprintf(buf, sizeof(buf),
            "<div id=\"sg%zu_%zu\" class=\"setting-row slot-empty\">"
            "<div class=\"setting-info\">"
            "<div id=\"sg%zu_%zu_l\" class=\"setting-label\"></div>"
            "<div id=\"sg%zu_%zu_d\" class=\"setting-desc\"></div>"
            "</div>"
            "<div class=\"setting-controls\">"
            "<div id=\"sg%zu_%zu_r\" class=\"reset-badge hidden\" data-event-click=\"reset_setting_slot(%zu, %zu)\">Reset</div>"
            "<div id=\"sg%zu_%zu_p\" class=\"btn btn-sm\" data-event-click=\"step_setting_slot(%zu, %zu, -1)\">&lt;</div>"
            "<div id=\"sg%zu_%zu_v\" class=\"setting-val\"></div>"
            "<div id=\"sg%zu_%zu_n\" class=\"btn btn-sm\" data-event-click=\"step_setting_slot(%zu, %zu, 1)\">&gt;</div>"
            "</div></div>",
            group, i, group, i, group, i,
            group, i, group, i,
            group, i, group, i,
            group, i,
            group, i, group, i);
        html += buf;
    }
    host_el->SetInnerRML(html);
    for (size_t i = 0; i < kMaxSettingSlots; ++i) {
        auto &s = tab_setting_slots[group][i];
        s = SettingSlotDom{};
        const SettingsSlotElements slot(host_el, "sg" + std::to_string(group) + "_" + std::to_string(i));
        s.row = slot.row;
        s.label = slot.Text("_l");
        s.desc = slot.Text("_d");
        s.reset = slot.Find("_r");
        s.prev = slot.Find("_p");
        s.val = slot.Text("_v");
        s.next = slot.Find("_n");
    }
    tab_slots_inited[group] = true;
}

void RmlRuntime::Impl::ReleaseHiddenSettingRows()
{
    // A theme switch would restyle and lay out hundreds of controls on
    // invisible tabs at once. Keep the visible controls and all row data,
    // filters and offsets. The existing idle pass rebuilds one tab at a time.
    for (size_t group = 0; group < kSettingsTabGroups; ++group) {
        const int pane = group ? static_cast<int>(group) : static_cast<int>(kSettingsTotalTabs);
        if (!tab_slots_inited[group] || (active_screen == "settings" && active_settings_pane == pane))
            continue;
        auto &slots = tab_setting_slots[group];
        if (!slots[0].row) continue;
        auto *list = slots[0].row->GetParentNode();
        if (!list) continue;
        for (auto &slot : slots) slot = SettingSlotDom{};
        tab_slots_inited[group] = false;
        tab_geometry_pending[group] = false;
        list->SetInnerRML("");
    }
    // Key bindings and storage have separate row builders and retain their
    // data when the corresponding pane is hidden.
    if (keybind_slots_inited && (active_screen != "settings" || active_settings_pane != 8)) {
        if (auto *row = keybind_slots[0].row) {
            auto *list = row->GetParentNode();
            for (auto &slot : keybind_slots) slot = KeyBindSlotDom{};
            keybind_slots_inited = false;
            if (list) list->SetInnerRML("");
        }
    }
    if (storage_slots[0].row && (active_screen != "settings" || active_settings_pane != 7)) {
        auto *list = storage_slots[0].row->GetParentNode();
        for (auto &slot : storage_slots) slot = StorageSlotDom{};
        if (list) list->SetInnerRML("");
    }
}

bool RmlRuntime::Impl::EnsureSettingSlotGroup(size_t group)
{
    if (group >= kSettingsTabGroups) return false;
    if (tab_slots_inited[group]) return false;
    auto it = docs.find("settings");
    if (it == docs.end() || !it->second) return false;
    static const char *const kHosts[kSettingsTabGroups] = {
        "search-slot-host", "tab1-slot-host", "tab2-slot-host",
        "tab3-slot-host", "tab4-slot-host", "tab5-slot-host", "tab6-slot-host"
    };
    static const char *const kPagers[kSettingsTabGroups] = {
        "search-pager", "tab1-pager", "tab2-pager",
        "tab3-pager", "tab4-pager", "tab5-pager", "tab6-pager"
    };
    static const char *const kPagerLbls[kSettingsTabGroups] = {
        "search-pager-lbl", "tab1-pager-lbl", "tab2-pager-lbl",
        "tab3-pager-lbl", "tab4-pager-lbl", "tab5-pager-lbl", "tab6-pager-lbl"
    };
    InitSettingSlotGroup(it->second, group, kHosts[group], kPagers[group], kPagerLbls[group]);
    return true;
}

bool RmlRuntime::Impl::EnsureKeyBindSlots()
{
    if (keybind_slots_inited) return false;
    auto it = docs.find("settings");
    if (it == docs.end() || !it->second) return false;
    Rml::ElementDocument *doc = it->second;

    keybind_pager = doc->GetElementById("keybind-pager");
    keybind_pager_lbl = VirtualListSlot::EnsureTextChild(doc->GetElementById("keybind-pager-lbl"));
    keybind_pager_vis = keybind_pager && !keybind_pager->IsClassSet("hidden");
    keybind_pager_cache.clear();

    Rml::Element *host_el = doc->GetElementById("keybind-slot-host");
    if (!host_el) return false;

    std::string html;
    html.reserve(kMaxKeyBindSlots * 560);
    for (size_t i = 0; i < kMaxKeyBindSlots; ++i) {
        char buf[640];
        std::snprintf(buf, sizeof(buf),
            "<div id=\"kb_%zu\" class=\"setting-row slot-empty\">"
            "<div class=\"setting-info\">"
            "<div id=\"kb_%zu_l\" class=\"setting-label\"></div>"
            "<div id=\"kb_%zu_d\" class=\"setting-desc\"></div>"
            "</div>"
            "<div class=\"setting-controls\">"
            "<div id=\"kb_%zu_p\" class=\"keycap\" data-event-click=\"start_keybind_slot(%zu)\"></div>"
            "<div id=\"kb_%zu_s\" class=\"keycap\" data-event-click=\"start_keybind_slot(%zu)\"></div>"
            "<div class=\"btn btn-sm\" data-event-click=\"start_keybind_slot(%zu)\">Bind</div>"
            "<div class=\"btn btn-sm\" data-event-click=\"clear_keybind_slot(%zu)\">Clear</div>"
            "</div></div>",
            i, i, i, i, i, i, i, i, i);
        html += buf;
    }
    host_el->SetInnerRML(html);
    for (size_t i = 0; i < kMaxKeyBindSlots; ++i) {
        auto &s = keybind_slots[i];
        s = KeyBindSlotDom{};
        const SettingsSlotElements slot(host_el, "kb_" + std::to_string(i));
        s.row = slot.row;
        s.label = slot.Text("_l");
        s.desc = slot.Text("_d");
        s.pri_el = slot.Find("_p");
        s.pri_txt = VirtualListSlot::EnsureTextChild(s.pri_el);
        s.sec_el = slot.Find("_s");
        s.sec_txt = VirtualListSlot::EnsureTextChild(s.sec_el);
    }
    keybind_slots_inited = true;
    return true;
}

void RmlRuntime::Impl::RebuildKeyBinds()
{
    EnsureKeyBindSlots();
    const fntech2_ui_caps_t profile_caps = ui_spec ? ui_spec->caps : FNTECH2_UICAP_NONE;

    keybind_rows.clear();
    for (const auto &def : GetKeyBindDefs(profile_caps)) {
        if (!IsKeyBindVisibleForCaps(def, profile_caps)) continue;
        if (keybind_cat != "all" && def.category && keybind_cat != def.category) continue;
        KeyBindRowView row;
        row.cmd = def.cmd;
        row.label = def.label;
        row.desc = def.desc;
        if (host.get_key_bindings) {
            host.get_key_bindings(def.cmd, row.primary, row.secondary);
        }
        keybind_rows.push_back(std::move(row));
    }
    SyncKeyBindSlots();
    dirty_layout = true;
}

void RmlRuntime::Impl::SyncKeyBindSlots()
{
    int total = static_cast<int>(keybind_rows.size());
    if (keybind_offset < 0) keybind_offset = 0;
    if (total > 0 && keybind_offset >= total)
        keybind_offset = std::max(0, total - static_cast<int>(kMaxKeyBindSlots));

    size_t shown = 0;
    for (size_t i = 0; i < kMaxKeyBindSlots; ++i) {
        auto &s = keybind_slots[i];
        if (!s.row) continue;
        size_t idx = static_cast<size_t>(keybind_offset) + i;
        if (idx < keybind_rows.size()) {
            const auto &rv = keybind_rows[idx];
            VirtualListSlot::SetSlotOccupied(s.row, s.visible, true);
            VirtualListSlot::SetText(s.label, s.cached_label, rv.label);
            VirtualListSlot::SetText(s.desc, s.cached_desc, rv.desc);

            const bool is_cap = bind_capture_active && EqualsIcase(rv.cmd, bind_capture_cmd);
            std::string pri_str = is_cap ? "Press key..." : (rv.primary.empty() ? "---" : rv.primary);
            std::string sec_str = rv.secondary.empty() ? "---" : rv.secondary;
            VirtualListSlot::SetText(s.pri_txt, s.cached_pri, pri_str);
            VirtualListSlot::SetText(s.sec_txt, s.cached_sec, sec_str);

            const bool pri_unb = !is_cap && rv.primary.empty();
            const bool sec_unb = rv.secondary.empty();
            if (s.pri_el && s.pri_unbound != pri_unb) {
                s.pri_unbound = pri_unb;
                s.pri_el->SetClass("unbound", pri_unb);
            }
            if (s.pri_el && s.capturing != is_cap) {
                s.capturing = is_cap;
                s.pri_el->SetClass("capturing", is_cap);
            }
            if (s.sec_el && s.sec_unbound != sec_unb) {
                s.sec_unbound = sec_unb;
                s.sec_el->SetClass("unbound", sec_unb);
            }
            shown++;
        } else {
            VirtualListSlot::SetSlotOccupied(s.row, s.visible, false);
        }
    }

    bool paging = total > static_cast<int>(kMaxKeyBindSlots);
    VirtualListSlot::SetVisible(keybind_pager, keybind_pager_vis, paging);
    if (paging) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Showing %d-%d of %d bindings",
                      keybind_offset + 1, keybind_offset + static_cast<int>(shown), total);
        VirtualListSlot::SetText(keybind_pager_lbl, keybind_pager_cache, std::string(buf));
    }
}

void RmlRuntime::Impl::SyncEpisodeSlots()
{
    for (size_t i = 0; i < kMaxEpisodeSlots; ++i) {
        auto &s = episode_slots[i];
        if (!s.btn) continue;
        if (i < episodes.size()) {
            VirtualListSlot::SetVisible(s.btn, s.visible, true);
            VirtualListSlot::SetText(s.label, s.cached_label, episodes[i].name);
        } else {
            VirtualListSlot::SetVisible(s.btn, s.visible, false);
        }
    }
    SetBound(episodes_count, static_cast<int>(episodes.size()), "episodes_count");
}

bool RmlRuntime::Impl::RefreshFavorites()
{
    std::vector<std::pair<int, std::string>> next;
    next.reserve(kMaxFavSlots);
    for (int i = 0; i < static_cast<int>(kMaxFavSlots); ++i) {
        char cname[16];
        std::snprintf(cname, sizeof(cname), "adr%d", i);
        std::string v = GetCvar(cname, "");
        if (!v.empty()) {
            next.emplace_back(i, std::move(v));
        }
    }
    if (next == fav_entries && favs_count == static_cast<int>(next.size())) {
        return false;
    }
    fav_entries = std::move(next);
    bool changed = SyncFavSlots();
    if (changed) dirty_layout = true;
    return changed;
}

bool RmlRuntime::Impl::SyncFavSlots()
{
    bool changed = false;
    for (size_t i = 0; i < kMaxFavSlots; ++i) {
        auto &s = fav_slots[i];
        if (!s.row) continue;
        if (i < fav_entries.size()) {
            if (!s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, true); changed = true; }
            std::string sl = "ADR" + std::to_string(fav_entries[i].first);
            if (s.cached_slot != sl) { VirtualListSlot::SetText(s.slot_lbl, s.cached_slot, sl); changed = true; }
            if (s.cached_addr != fav_entries[i].second) { VirtualListSlot::SetText(s.addr, s.cached_addr, fav_entries[i].second); changed = true; }
        } else {
            if (s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, false); changed = true; }
        }
    }
    if (favs_count != static_cast<int>(fav_entries.size())) changed = true;
    SetBound(favs_count, static_cast<int>(fav_entries.size()), "favs_count");
    return changed;
}

void RmlRuntime::Impl::SyncDmFlagsFromInt(int flags)
{
    SetBound(host_dmflags, flags, "host_dmflags");
    SetBound(dmf_falling,      (flags & (1 << 3)) == 0,  "dmf_falling");
    SetBound(dmf_weapstay,     (flags & (1 << 2)) != 0,  "dmf_weapstay");
    SetBound(dmf_instant,      (flags & (1 << 4)) != 0,  "dmf_instant");
    SetBound(dmf_powerups,     (flags & (1 << 1)) == 0,  "dmf_powerups");
    SetBound(dmf_health,       (flags & (1 << 0)) == 0,  "dmf_health");
    SetBound(dmf_armor,        (flags & (1 << 11)) == 0, "dmf_armor");
    SetBound(dmf_farthest,     (flags & (1 << 9)) != 0,  "dmf_farthest");
    SetBound(dmf_samemap,      (flags & (1 << 5)) != 0,  "dmf_samemap");
    SetBound(dmf_forcerespawn, (flags & (1 << 10)) != 0, "dmf_forcerespawn");
    SetBound(dmf_infammo,      (flags & (1 << 13)) != 0, "dmf_infammo");
    SetBound(dmf_fixedfov,     (flags & (1 << 15)) != 0, "dmf_fixedfov");
    SetBound(dmf_quaddrop,     (flags & (1 << 14)) != 0, "dmf_quaddrop");
}

void RmlRuntime::Impl::SyncSettingsTabVisibility(bool force_all)
{
    constexpr int kTabs = static_cast<int>(kSettingsTotalTabs);
    constexpr int kSearchPane = kTabs;
    int target_pane = !settings_filter.empty() ? kSearchPane : std::clamp(settings_tab, 0, kTabs - 1);
    int target_btn = settings_filter.empty() ? std::clamp(settings_tab, 0, kTabs - 1) : -1;
    if (!force_all && target_pane == active_settings_pane && target_btn == active_settings_btn) {
        return;
    }
    if (force_all) {
        for (int i = 0; i < kTabs; ++i) {
            if (settings_tab_btns[i]) {
                settings_tab_btns[i]->SetClass("active", i == target_btn);
            }
        }
        for (int i = 0; i <= kSearchPane; ++i) {
            if (settings_panes[i]) {
                const bool vis = (i == target_pane);
                settings_panes[i]->SetClass("tab-inactive", false);
                settings_panes[i]->SetProperty(Rml::PropertyId::Visibility,
                    vis ? Rml::Style::Visibility::Visible : Rml::Style::Visibility::Hidden);
            }
        }
    } else {
        if (active_settings_btn >= 0 && active_settings_btn < kTabs && settings_tab_btns[active_settings_btn])
            settings_tab_btns[active_settings_btn]->SetClass("active", false);
        if (target_btn >= 0 && target_btn < kTabs && settings_tab_btns[target_btn])
            settings_tab_btns[target_btn]->SetClass("active", true);
        if (active_settings_pane >= 0 && active_settings_pane <= kSearchPane && settings_panes[active_settings_pane])
            settings_panes[active_settings_pane]->SetProperty(Rml::PropertyId::Visibility, Rml::Style::Visibility::Hidden);
        if (target_pane >= 0 && target_pane <= kSearchPane && settings_panes[target_pane]) {
            settings_panes[target_pane]->SetProperty(Rml::PropertyId::Visibility, Rml::Style::Visibility::Visible);
            TriggerPaneEntrance(settings_panes[target_pane], 10.0f, 0.0f);
        }
    }
    active_settings_pane = target_pane;
    active_settings_btn = target_btn;
}

void RmlRuntime::Impl::InitDocumentSlots(const std::string &screen, Rml::ElementDocument *doc)
{
    if (!doc) return;
    if (screen == "title") {
        /* Title screen uses declarative preset plinth with step_preset(-1/1) */
    } else if (screen == "settings") {
        InitPresetCards(doc);
        for (int i = 0; i < static_cast<int>(kSettingsTotalTabs); ++i) {
            settings_tab_btns[i] = doc->GetElementById("tab-btn-" + std::to_string(i));
            settings_panes[i] = doc->GetElementById("pane-tab-" + std::to_string(i));
        }
        settings_panes[kSettingsTotalTabs] = doc->GetElementById("pane-search");
        /* Settings tab slot groups (0..6) and Key Bindings (Tab 8) are created lazily on first
         * tab visit or idle warm-up so cold-opening Settings (Tab 0) stays well under 5 ms. */
        SyncSettingsTabVisibility(true);
    } else if (screen == "campaigns") {
        if (Rml::Element *ep_host = doc->GetElementById("episodes-slot-host")) {
            std::string html;
            for (size_t i = 0; i < kMaxEpisodeSlots; ++i) {
                char buf[220];
                std::snprintf(buf, sizeof(buf),
                    "<div id=\"ep_%zu\" class=\"tab-btn hidden\" data-event-click=\"launch_episode_slot(%zu)\">"
                    "<span id=\"ep_%zu_l\"></span><span class=\"tab-num\">PLAY</span></div>",
                    i, i, i);
                html += buf;
            }
            ep_host->SetInnerRML(html);
            for (size_t i = 0; i < kMaxEpisodeSlots; ++i) {
                auto &s = episode_slots[i];
                s = EpisodeSlotDom{};
                std::string p = "ep_" + std::to_string(i);
                s.btn = doc->GetElementById(p);
                s.label = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_l"));
                s.visible = false;
            }
        }
        if (Rml::Element *host_el = doc->GetElementById("maps-slot-host")) {
            std::string html;
            for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                char buf[384];
                std::snprintf(buf, sizeof(buf),
                    "<div id=\"mr_%zu\" class=\"table-row hidden\" data-event-mouseover=\"preview_map_slot(%zu)\" data-event-click=\"launch_map_slot(%zu)\">"
                    "<div id=\"mr_%zu_t\" class=\"col-grow\"></div>"
                    "<div id=\"mr_%zu_b\" class=\"col-md\"></div>"
                    "<div id=\"mr_%zu_y\" class=\"col-sm\"></div>"
                    "<div class=\"col-sm\">PLAY &gt;</div></div>",
                    i, i, i, i, i, i);
                html += buf;
            }
            host_el->SetInnerRML(html);
            for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                auto &s = map_slots[i];
                s = MapSlotDom{};
                std::string p = "mr_" + std::to_string(i);
                s.row = doc->GetElementById(p);
                s.title = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_t"));
                s.bsp = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_b"));
                s.types = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_y"));
                s.visible = false;
            }
        }
        maps_list.BindLabels(doc, "maps-window-lbl");
    } else if (screen == "multiplayer") {
        if (Rml::Element *host_el = doc->GetElementById("servers-slot-host")) {
            std::string html;
            for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                char buf[512];
                std::snprintf(buf, sizeof(buf),
                    "<div id=\"svr_%zu\" class=\"table-row hidden\" data-event-click=\"select_server_slot(%zu)\" data-event-dblclick=\"connect_server_slot(%zu)\">"
                    "<div id=\"svr_%zu_n\" class=\"col-grow\"></div>"
                    "<div id=\"svr_%zu_d\" class=\"col-sm\"></div>"
                    "<div id=\"svr_%zu_m\" class=\"col-md\"></div>"
                    "<div id=\"svr_%zu_p\" class=\"col-sm\"></div>"
                    "<div id=\"svr_%zu_g\" class=\"col-sm\"></div></div>",
                    i, i, i, i, i, i, i, i);
                html += buf;
            }
            host_el->SetInnerRML(html);
            for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                auto &s = server_slots[i];
                s = ServerSlotDom{};
                std::string p = "svr_" + std::to_string(i);
                s.row = doc->GetElementById(p);
                s.name = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_n"));
                s.mod = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_d"));
                s.map = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_m"));
                s.players = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_p"));
                s.ping = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_g"));
                s.visible = false;
            }
        }
        servers_list.BindLabels(doc, "servers-window-lbl");
        if (Rml::Element *fav_host = doc->GetElementById("favs-slot-host")) {
            std::string html;
            for (size_t i = 0; i < kMaxFavSlots; ++i) {
                char buf[512];
                std::snprintf(buf, sizeof(buf),
                    "<div id=\"fav_%zu\" class=\"table-row hidden\">"
                    "<div id=\"fav_%zu_s\" class=\"col-sm\" style=\"text-align: left;\"></div>"
                    "<div id=\"fav_%zu_a\" class=\"col-grow\"></div>"
                    "<div class=\"col-sm\"><span class=\"btn btn-primary btn-sm\" data-event-click=\"connect_fav_slot(%zu)\">Join</span></div>"
                    "<div class=\"col-sm\"><span class=\"btn btn-danger btn-sm\" data-event-click=\"remove_fav_slot(%zu)\">Remove</span></div>"
                    "</div>",
                    i, i, i, i, i);
                html += buf;
            }
            fav_host->SetInnerRML(html);
            for (size_t i = 0; i < kMaxFavSlots; ++i) {
                auto &s = fav_slots[i];
                s = FavSlotDom{};
                std::string p = "fav_" + std::to_string(i);
                s.row = doc->GetElementById(p);
                s.slot_lbl = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_s"));
                s.addr = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_a"));
                s.visible = false;
            }
        }
    } else if (screen == "demos") {
        if (Rml::Element *host_el = doc->GetElementById("demos-slot-host")) {
            std::string html;
            for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                char buf[320];
                std::snprintf(buf, sizeof(buf),
                    "<div id=\"dr_%zu\" class=\"table-row hidden\" data-event-click=\"play_demo_slot(%zu)\">"
                    "<div id=\"dr_%zu_n\" class=\"col-grow\"></div>"
                    "<div id=\"dr_%zu_e\" class=\"col-md\"></div>"
                    "<div class=\"col-sm\">PLAY &gt;</div></div>",
                    i, i, i, i);
                html += buf;
            }
            host_el->SetInnerRML(html);
            for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                auto &s = demo_slots[i];
                s = DemoSlotDom{};
                std::string p = "dr_" + std::to_string(i);
                s.row = doc->GetElementById(p);
                s.name = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_n"));
                s.ext = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_e"));
                s.visible = false;
            }
        }
        demos_list.BindLabels(doc, "demos-window-lbl");
    } else if (screen == "saves") {
        if (Rml::Element *host_el = doc->GetElementById("saves-slot-host")) {
            std::string html;
            for (size_t i = 0; i < kMaxSaveSlots; ++i) {
                char buf[640];
                std::snprintf(buf, sizeof(buf),
                    "<div id=\"sav_%zu\" class=\"table-row hidden\">"
                    "<div id=\"sav_%zu_l\" class=\"col-md\"></div>"
                    "<div id=\"sav_%zu_c\" class=\"col-grow\"></div>"
                    "<div class=\"col-sm\"><span id=\"sav_%zu_ld\" class=\"btn btn-sm hidden\" data-event-click=\"load_save_slot(%zu)\">Load</span></div>"
                    "<div id=\"sav_%zu_sc\" class=\"col-sm hidden\"><span id=\"sav_%zu_sv\" class=\"btn btn-primary btn-sm hidden\" data-event-click=\"write_save_slot(%zu)\">Save</span></div>"
                    "<div class=\"col-sm\"><span id=\"sav_%zu_dl\" class=\"btn btn-danger btn-sm hidden\" data-event-click=\"delete_save_slot(%zu)\">Delete</span></div>"
                    "</div>",
                    i, i, i, i, i, i, i, i, i, i);
                html += buf;
            }
            host_el->SetInnerRML(html);
            for (size_t i = 0; i < kMaxSaveSlots; ++i) {
                auto &s = save_slots[i];
                s = SaveSlotDom{};
                std::string p = "sav_" + std::to_string(i);
                s.row = doc->GetElementById(p);
                s.label = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_l"));
                s.comment = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_c"));
                s.load_btn = doc->GetElementById(p + "_ld");
                s.save_col = doc->GetElementById(p + "_sc");
                s.save_btn = doc->GetElementById(p + "_sv");
                s.del_btn = doc->GetElementById(p + "_dl");
                s.visible = false;
                s.occupied = false;
                s.writable = false;
                s.deletable = false;
                s.save_col_vis = false;
            }
        }
    } else if (screen == "mods") {
        if (Rml::Element *host_el = doc->GetElementById("mods-slot-host")) {
            std::string html;
            for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                char buf[340];
                std::snprintf(buf, sizeof(buf),
                    "<div id=\"mod_%zu\" class=\"table-row hidden\" data-event-click=\"load_mod_slot(%zu)\">"
                    "<div id=\"mod_%zu_t\" class=\"col-grow\"></div>"
                    "<div id=\"mod_%zu_d\" class=\"col-md\"></div>"
                    "<div id=\"mod_%zu_s\" class=\"col-sm\"></div></div>",
                    i, i, i, i, i);
                html += buf;
            }
            host_el->SetInnerRML(html);
            for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                auto &s = mod_slots[i];
                s = ModSlotDom{};
                std::string p = "mod_" + std::to_string(i);
                s.row = doc->GetElementById(p);
                s.title = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_t"));
                s.dir = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_d"));
                s.status = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_s"));
                s.visible = false;
                s.active = false;
            }
        }
    } else if (screen == "hud_editor") {
        InitHudEditorSlots(doc);
    }
}

void RmlRuntime::Impl::SyncStorageSlots()
{
    for (size_t i = 0; i < kMaxStorageSlots; ++i) {
        auto &s = storage_slots[i];
        if (!s.row) continue;
        if (i < storage_rows.size()) {
            VirtualListSlot::SetVisible(s.row, s.visible, true);
            VirtualListSlot::SetText(s.label, s.cached_label, storage_rows[i].label);
            VirtualListSlot::SetText(s.path, s.cached_path, storage_rows[i].path);
            VirtualListSlot::SetText(s.size, s.cached_size, storage_rows[i].size_label);
        } else {
            VirtualListSlot::SetVisible(s.row, s.visible, false);
        }
    }
}

void RmlRuntime::Impl::SyncSettingsGroupSlots(int group)
{
    if (group < 0 || group >= static_cast<int>(kSettingsTabGroups)) return;
    const auto &rows = tab_settings[group];
    int &offset = tab_offsets[group];
    int total = static_cast<int>(rows.size());
    if (offset < 0) offset = 0;
    if (total > 0 && offset >= total)
        offset = std::max(0, total - static_cast<int>(kMaxSettingSlots));

    size_t shown = 0;
    for (size_t i = 0; i < kMaxSettingSlots; ++i) {
        auto &s = tab_setting_slots[group][i];
        if (!s.row) continue;
        size_t idx = static_cast<size_t>(offset) + i;
        if (idx < rows.size()) {
            const auto &rv = rows[idx];
            VirtualListSlot::SetSlotOccupied(s.row, s.visible, true);
            if (s.disabled != !rv.enabled) {
                s.disabled = !rv.enabled;
                s.row->SetClass("disabled", s.disabled);
                if (s.prev) s.prev->SetClass("hidden", s.disabled);
                if (s.next) s.next->SetClass("hidden", s.disabled);
            }
            VirtualListSlot::SetVisible(s.reset, s.modified, rv.modified);
            VirtualListSlot::SetText(s.label, s.cached_label, rv.label);
            VirtualListSlot::SetText(s.desc, s.cached_desc, rv.desc);
            VirtualListSlot::SetText(s.val, s.cached_val, rv.value_label);
            shown++;
        } else {
            VirtualListSlot::SetSlotOccupied(s.row, s.visible, false);
        }
    }

    bool paging = total > static_cast<int>(kMaxSettingSlots);
    VirtualListSlot::SetVisible(settings_pagers[group], settings_pager_vis[group], paging);
    if (paging) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Showing %d-%d of %d settings",
                      offset + 1, offset + static_cast<int>(shown), total);
        VirtualListSlot::SetText(settings_pager_lbls[group], settings_pager_cache[group], std::string(buf));
    }
}

void RmlRuntime::Impl::SyncSettingsSlots()
{
    int group = !settings_filter.empty() ? 0 : settings_tab;
    if (group >= 0 && group < static_cast<int>(kSettingsTabGroups)) {
        SyncSettingsGroupSlots(group);
    }
}

bool RmlRuntime::Impl::SyncMapSlots()
{
    bool need_layout = false;
    for (size_t i = 0; i < kMaxVisibleRows; ++i) {
        auto &s = map_slots[i];
        if (!s.row) continue;
        if (i < vis_maps.size()) {
            if (!s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, true); need_layout = true; }
            need_layout |= VirtualListSlot::SetTextFast(s.title, s.cached_title, s.base_title, vis_maps[i].title, false);
            need_layout |= VirtualListSlot::SetTextFast(s.bsp, s.cached_bsp, s.base_bsp, vis_maps[i].bsp, false);
            need_layout |= VirtualListSlot::SetTextFast(s.types, s.cached_types, s.base_types, vis_maps[i].types, true);
        } else {
            if (s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, false); need_layout = true; }
        }
    }
    SetBound(maps_visible_count, static_cast<int>(vis_maps.size()), "maps_visible_count");
    return need_layout;
}

bool RmlRuntime::Impl::SyncServerSlots()
{
    bool need_layout = false;
    for (size_t i = 0; i < kMaxVisibleRows; ++i) {
        auto &s = server_slots[i];
        if (!s.row) continue;
        if (i < vis_servers.size()) {
            const auto &sv = vis_servers[i];
            if (!s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, true); need_layout = true; }
            bool is_sel = (!selected_server_addr.empty() && selected_server_addr == sv.address);
            if (s.selected != is_sel) {
                s.selected = is_sel;
                s.row->SetClass("active", is_sel);
                need_layout = true;
            }
            need_layout |= VirtualListSlot::SetTextFast(s.name, s.cached_name, s.base_name, sv.name, false);
            need_layout |= VirtualListSlot::SetTextFast(s.mod, s.cached_mod, s.base_mod, sv.mod.empty() ? std::string("baseq2") : sv.mod, false);
            need_layout |= VirtualListSlot::SetTextFast(s.map, s.cached_map, s.base_map, sv.map, false);
            need_layout |= VirtualListSlot::SetTextFast(s.players, s.cached_players, s.base_players, sv.players, true);
            need_layout |= VirtualListSlot::SetTextFast(s.ping, s.cached_ping, s.base_ping, std::to_string(sv.ping) + " ms", true);
        } else {
            if (s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, false); need_layout = true; }
            if (s.selected) { s.selected = false; s.row->SetClass("active", false); }
        }
    }
    return need_layout;
}

bool RmlRuntime::Impl::SyncDemoSlots()
{
    bool need_layout = false;
    for (size_t i = 0; i < kMaxVisibleRows; ++i) {
        auto &s = demo_slots[i];
        if (!s.row) continue;
        if (i < vis_demos.size()) {
            if (!s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, true); need_layout = true; }
            need_layout |= VirtualListSlot::SetTextFast(s.name, s.cached_name, s.base_name, vis_demos[i].name, false);
            need_layout |= VirtualListSlot::SetTextFast(s.ext, s.cached_ext, s.base_ext, vis_demos[i].ext, false);
        } else {
            if (s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, false); need_layout = true; }
        }
    }
    SetBound(demos_visible_count, static_cast<int>(vis_demos.size()), "demos_visible_count");
    return need_layout;
}

bool RmlRuntime::Impl::SyncSaveSlots()
{
    bool changed = false;
    for (size_t i = 0; i < kMaxSaveSlots; ++i) {
        auto &s = save_slots[i];
        if (!s.row) continue;
        if (i < vis_saves.size()) {
            const auto &sv = vis_saves[i];
            if (!s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, true); changed = true; }
            if (s.cached_label != sv.label) { VirtualListSlot::SetText(s.label, s.cached_label, sv.label); changed = true; }
            if (s.cached_comment != sv.comment) { VirtualListSlot::SetText(s.comment, s.cached_comment, sv.comment); changed = true; }
            const bool can_load = sv.occupied && (!cap_career || load_only);
            if (s.occupied != can_load) { VirtualListSlot::SetVisible(s.load_btn, s.occupied, can_load); changed = true; }
            const bool show_write = in_game && !load_only;
            if (s.save_col_vis != show_write) { VirtualListSlot::SetVisible(s.save_col, s.save_col_vis, show_write); changed = true; }
            const bool can_write = show_write && sv.writable;
            if (s.writable != can_write) { VirtualListSlot::SetVisible(s.save_btn, s.writable, can_write); changed = true; }
            if (s.deletable != sv.deletable) { VirtualListSlot::SetVisible(s.del_btn, s.deletable, sv.deletable); changed = true; }
        } else {
            if (s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, false); changed = true; }
        }
    }
    return changed;
}

bool RmlRuntime::Impl::SyncModSlots()
{
    bool changed = false;
    for (size_t i = 0; i < kMaxVisibleRows; ++i) {
        auto &s = mod_slots[i];
        if (!s.row) continue;
        if (i < vis_mods.size()) {
            if (!s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, true); changed = true; }
            if (s.cached_title != vis_mods[i].title) { VirtualListSlot::SetText(s.title, s.cached_title, vis_mods[i].title); changed = true; }
            if (s.cached_dir != vis_mods[i].dir) { VirtualListSlot::SetText(s.dir, s.cached_dir, vis_mods[i].dir); changed = true; }
            bool is_act = EqualsIcase(vis_mods[i].dir, active_game_dir);
            if (s.active != is_act) {
                s.active = is_act;
                s.row->SetClass("active-row", is_act);
                changed = true;
            }
            const std::string st = is_act ? std::string("ACTIVE") : std::string("LOAD >");
            if (s.cached_status != st) { VirtualListSlot::SetText(s.status, s.cached_status, st); changed = true; }
        } else {
            if (s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, false); changed = true; }
        }
    }
    if (mods_visible_count != static_cast<int>(vis_mods.size())) changed = true;
    SetBound(mods_visible_count, static_cast<int>(vis_mods.size()), "mods_visible_count");
    return changed;
}

bool RmlRuntime::Impl::EnsureOnlineMpSlots()
{
    if (online_mp_slots_inited) return false;
    auto it = docs.find("multiplayer");
    if (it == docs.end() || !it->second) return false;
    Rml::ElementDocument *doc = it->second;

    if (Rml::Element *lhost = doc->GetElementById("online-lobbies-slot-host")) {
        std::string html;
        html.reserve(kMaxOnlineSlots * 360);
        for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
            char buf[420];
            std::snprintf(buf, sizeof(buf),
                "<div id=\"olob_%zu\" class=\"table-row hidden\" data-event-click=\"join_online_lobby_slot(%zu)\">"
                "<div id=\"olob_%zu_n\" class=\"col-grow\"></div>"
                "<div id=\"olob_%zu_m\" class=\"col-md\"></div>"
                "<div id=\"olob_%zu_p\" class=\"col-sm\"></div>"
                "<div id=\"olob_%zu_a\" class=\"col-sm\"></div></div>",
                i, i, i, i, i, i);
            html += buf;
        }
        lhost->SetInnerRML(html);
        for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
            auto &s = online_lobby_slots[i];
            s = OnlineLobbySlotDom{};
            std::string p = "olob_" + std::to_string(i);
            s.row = doc->GetElementById(p);
            s.name = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_n"));
            s.map = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_m"));
            s.players = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_p"));
            s.action = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_a"));
        }
    }

    if (Rml::Element *mhost = doc->GetElementById("online-members-slot-host")) {
        std::string html;
        html.reserve(kMaxOnlineSlots * 520);
        for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
            char buf[580];
            std::snprintf(buf, sizeof(buf),
                "<div id=\"omem_%zu\" class=\"table-row online-member-row hidden\">"
                "<div id=\"omem_%zu_n\" class=\"col-grow\"></div>"
                "<div id=\"omem_%zu_p\" class=\"col-sm\"></div>"
                "<div id=\"omem_%zu_r\" class=\"col-sm\"></div>"
                "<div class=\"online-member-actions\">"
                "<div id=\"omem_%zu_mu\" class=\"btn btn-sm hidden\" data-event-click=\"mute_online_member_slot(%zu)\">Mute</div>"
                "<div id=\"omem_%zu_kk\" class=\"btn btn-danger btn-sm hidden\" data-event-click=\"kick_online_member_slot(%zu)\">Kick</div>"
                "</div></div>",
                i, i, i, i, i, i, i, i);
            html += buf;
        }
        mhost->SetInnerRML(html);
        for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
            auto &s = online_member_slots[i];
            s = OnlineMemberSlotDom{};
            std::string p = "omem_" + std::to_string(i);
            s.row = doc->GetElementById(p);
            s.name = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_n"));
            s.plat = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_p"));
            s.role = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_r"));
            s.mute_btn = doc->GetElementById(p + "_mu");
            s.mute_txt = VirtualListSlot::EnsureTextChild(s.mute_btn);
            s.kick_btn = doc->GetElementById(p + "_kk");
        }
    }

    if (Rml::Element *fhost = doc->GetElementById("online-friends-slot-host")) {
        std::string html;
        html.reserve(kMaxOnlineSlots * 520);
        for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
            char buf[580];
            std::snprintf(buf, sizeof(buf),
                "<div id=\"ofr_%zu\" class=\"table-row online-friend-row hidden\">"
                "<div class=\"online-friend-info\">"
                "<div id=\"ofr_%zu_n\" class=\"online-friend-name\"></div>"
                "<div id=\"ofr_%zu_p\" class=\"online-friend-presence\"></div>"
                "</div>"
                "<div class=\"toolbar\">"
                "<div id=\"ofr_%zu_inv\" class=\"btn btn-sm hidden\" data-event-click=\"invite_online_friend_slot(%zu)\">Invite</div>"
                "<div id=\"ofr_%zu_jn\" class=\"btn btn-primary btn-sm hidden\" data-event-click=\"join_online_friend_slot(%zu)\">Join</div>"
                "</div></div>",
                i, i, i, i, i, i, i);
            html += buf;
        }
        fhost->SetInnerRML(html);
        for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
            auto &s = online_friend_slots[i];
            s = OnlineFriendSlotDom{};
            std::string p = "ofr_" + std::to_string(i);
            s.row = doc->GetElementById(p);
            s.name = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_n"));
            s.presence = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_p"));
            s.invite_btn = doc->GetElementById(p + "_inv");
            s.join_btn = doc->GetElementById(p + "_jn");
        }
    }

    online_mp_slots_inited = true;
    return true;
}

bool RmlRuntime::Impl::EnsureOnlineAddonSlots()
{
    if (online_addon_slots_inited) return false;
    auto it = docs.find("mods");
    if (it == docs.end() || !it->second) return false;
    Rml::ElementDocument *doc = it->second;
    Rml::Element *ahost = doc->GetElementById("addons-slot-host");
    if (!ahost) return false;

    std::string html;
    html.reserve(kMaxOnlineSlots * 460);
    for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
            "<div id=\"oadd_%zu\" class=\"table-row online-addon-row hidden\">"
            "<div id=\"oadd_%zu_t\" class=\"col-grow\"></div>"
            "<div id=\"oadd_%zu_v\" class=\"col-sm\"></div>"
            "<div id=\"oadd_%zu_s\" class=\"col-sm\"></div>"
            "<div class=\"online-action-col\"><div id=\"oadd_%zu_dl\" class=\"btn btn-primary btn-sm\" data-event-click=\"download_online_addon_slot(%zu)\">Download</div></div>"
            "</div>",
            i, i, i, i, i, i);
        html += buf;
    }
    ahost->SetInnerRML(html);
    for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
        auto &s = online_addon_slots[i];
        s = OnlineAddonSlotDom{};
        std::string p = "oadd_" + std::to_string(i);
        s.row = doc->GetElementById(p);
        s.title = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_t"));
        s.ver = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_v"));
        s.size = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_s"));
        s.dl_btn = doc->GetElementById(p + "_dl");
        s.dl_txt = VirtualListSlot::EnsureTextChild(s.dl_btn);
    }
    online_addon_slots_inited = true;
    return true;
}

bool RmlRuntime::Impl::SyncOnlineLobbySlots()
{
    bool changed = false;
    for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
        auto &s = online_lobby_slots[i];
        if (!s.row) continue;
        if (i < online_lobbies.size()) {
            const auto &it = online_lobbies[i];
            if (!s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, true); changed = true; }
            std::string nm = it.server_name.empty() ? it.lobby_id : it.server_name;
            if (it.crossplay) nm += " [XP]";
            std::string mp = it.map_name.empty() ? "-" : it.map_name;
            std::string pl = std::to_string(it.current_players) + "/" + std::to_string(std::max(1, it.max_players));
            std::string ac = !it.room_code.empty() ? (it.room_code + " >") : "JOIN >";
            if (s.cached_name != nm) { VirtualListSlot::SetText(s.name, s.cached_name, nm); changed = true; }
            if (s.cached_map != mp) { VirtualListSlot::SetText(s.map, s.cached_map, mp); changed = true; }
            if (s.cached_players != pl) { VirtualListSlot::SetText(s.players, s.cached_players, pl); changed = true; }
            if (s.cached_action != ac) { VirtualListSlot::SetText(s.action, s.cached_action, ac); changed = true; }
        } else {
            if (s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, false); changed = true; }
        }
    }
    SetBound(online_lobbies_count, static_cast<int>(online_lobbies.size()), "online_lobbies_count");
    return changed;
}

bool RmlRuntime::Impl::SyncOnlineMemberSlots()
{
    bool changed = false;
    for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
        auto &s = online_member_slots[i];
        if (!s.row) continue;
        if (i < online_members.size()) {
            const auto &m = online_members[i];
            if (!s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, true); changed = true; }
            std::string nm = m.display_name.empty() ? m.social_id : m.display_name;
            if (m.is_local) nm += " (You)";
            if (m.is_speaking) nm += " [Speaking]";
            std::string pt = m.platform_tag.empty() ? "PC" : m.platform_tag;
            std::string rl = m.is_host ? "HOST" : "MEMBER";
            const bool show_mute = online_has_voice && !m.is_local;
            const bool show_kick = online_is_host && !m.is_local;
            std::string mlbl = m.is_muted ? "Unmute" : "Mute";
            if (s.cached_name != nm) { VirtualListSlot::SetText(s.name, s.cached_name, nm); changed = true; }
            if (s.cached_plat != pt) { VirtualListSlot::SetText(s.plat, s.cached_plat, pt); changed = true; }
            if (s.cached_role != rl) { VirtualListSlot::SetText(s.role, s.cached_role, rl); changed = true; }
            if (s.mute_vis != show_mute) { VirtualListSlot::SetVisible(s.mute_btn, s.mute_vis, show_mute); changed = true; }
            if (show_mute && s.cached_mute != mlbl) { VirtualListSlot::SetText(s.mute_txt, s.cached_mute, mlbl); changed = true; }
            if (s.kick_vis != show_kick) { VirtualListSlot::SetVisible(s.kick_btn, s.kick_vis, show_kick); changed = true; }
        } else {
            if (s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, false); changed = true; }
        }
    }
    SetBound(online_members_count, static_cast<int>(online_members.size()), "online_members_count");
    return changed;
}

bool RmlRuntime::Impl::SyncOnlineFriendSlots()
{
    bool changed = false;
    for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
        auto &s = online_friend_slots[i];
        if (!s.row) continue;
        if (i < online_friends.size()) {
            const auto &f = online_friends[i];
            if (!s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, true); changed = true; }
            std::string pr = !f.presence.empty() ? f.presence
                           : (f.in_same_game ? ("Playing " + profile_title)
                                             : (f.persona_state > 0 ? "Online" : "Offline"));
            const bool can_inv = online_has_friends && (online_in_lobby || in_game);
            const bool can_jn = !f.connect_string.empty();
            if (s.cached_name != f.persona_name) { VirtualListSlot::SetText(s.name, s.cached_name, f.persona_name); changed = true; }
            if (s.cached_presence != pr) { VirtualListSlot::SetText(s.presence, s.cached_presence, pr); changed = true; }
            if (s.invite_vis != can_inv) { VirtualListSlot::SetVisible(s.invite_btn, s.invite_vis, can_inv); changed = true; }
            if (s.join_vis != can_jn) { VirtualListSlot::SetVisible(s.join_btn, s.join_vis, can_jn); changed = true; }
        } else {
            if (s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, false); changed = true; }
        }
    }
    SetBound(online_friends_count, static_cast<int>(online_friends.size()), "online_friends_count");
    return changed;
}

bool RmlRuntime::Impl::SyncOnlineAddonSlots()
{
    bool changed = false;
    for (size_t i = 0; i < kMaxOnlineSlots; ++i) {
        auto &s = online_addon_slots[i];
        if (!s.row) continue;
        if (i < online_addons.size()) {
            const auto &a = online_addons[i];
            if (!s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, true); changed = true; }
            std::string ver = a.version.empty() ? "1.0" : a.version;
            char sz_buf[32];
            if (a.size_bytes >= 1024ull * 1024ull) {
                std::snprintf(sz_buf, sizeof(sz_buf), "%.1f MB", static_cast<double>(a.size_bytes) / (1024.0 * 1024.0));
            } else if (a.size_bytes >= 1024ull) {
                std::snprintf(sz_buf, sizeof(sz_buf), "%u KB", static_cast<unsigned>(a.size_bytes / 1024ull));
            } else {
                std::snprintf(sz_buf, sizeof(sz_buf), "%u B", static_cast<unsigned>(a.size_bytes));
            }
            std::string dl_lbl = a.installed ? "Installed" : "Download";
            if (s.cached_title != a.title) { VirtualListSlot::SetText(s.title, s.cached_title, a.title); changed = true; }
            if (s.cached_ver != ver) { VirtualListSlot::SetText(s.ver, s.cached_ver, ver); changed = true; }
            if (s.cached_size != sz_buf) { VirtualListSlot::SetText(s.size, s.cached_size, std::string(sz_buf)); changed = true; }
            if (s.cached_dl != dl_lbl) { VirtualListSlot::SetText(s.dl_txt, s.cached_dl, dl_lbl); changed = true; }
            if (s.installed != a.installed) {
                s.installed = a.installed;
                if (s.dl_btn) s.dl_btn->SetClass("btn-primary", !a.installed);
                changed = true;
            }
        } else {
            if (s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, false); changed = true; }
        }
    }
    SetBound(online_addons_count, static_cast<int>(online_addons.size()), "online_addons_count");
    return changed;
}

void RmlRuntime::Impl::RefreshOnlineState(bool fetch_lists)
{
    OnlineSnapshot snap{};
    if (cap_online_services && host.online_get_snapshot) {
        host.online_get_snapshot(snap);
    }
    online_snap = snap;

    const bool any_loaded = cap_online_services && (snap.platform_loaded || snap.service_loaded);
    const uint64_t pcaps = snap.platform_loaded ? snap.platform_caps : 0ull;
    const uint64_t scaps = snap.service_loaded ? snap.service_caps : 0ull;

    SetBound(online_any_loaded, any_loaded, "online_any_loaded");
    SetBound(online_platform_loaded, snap.platform_loaded, "online_platform_loaded");
    SetBound(online_platform_logged_on, snap.platform_loaded && snap.platform_logged_on, "online_platform_logged_on");
    SetBound(online_service_loaded, snap.service_loaded, "online_service_loaded");
    SetBound(online_signed_in, snap.service_loaded && snap.signed_in, "online_signed_in");
    SetBound(online_in_lobby, snap.service_loaded && snap.in_lobby, "online_in_lobby");
    SetBound(online_is_host, snap.service_loaded && snap.in_lobby && snap.is_lobby_host, "online_is_host");
    SetBound(online_can_signin, (scaps & FNTECH2_ONLINE_CAP_SESSION_AUTH) != 0ull, "online_can_signin");
    SetBound(online_can_search_lobbies, (scaps & FNTECH2_ONLINE_CAP_LOBBY_SEARCH) != 0ull, "online_can_search_lobbies");
    SetBound(online_can_host_lobby, (scaps & FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN) != 0ull, "online_can_host_lobby");
    SetBound(online_has_chat, (scaps & FNTECH2_ONLINE_CAP_TEXT_CHAT) != 0ull, "online_has_chat");
    SetBound(online_has_voice, (scaps & FNTECH2_ONLINE_CAP_VOICE) != 0ull, "online_has_voice");
    SetBound(online_voice_tx, snap.voice_transmitting, "online_voice_tx");
    SetBound(online_has_friends, (pcaps & FNTECH2_PLATFORM_CAP_FRIENDS) != 0ull, "online_has_friends");
    SetBound(online_has_overlay, (pcaps & FNTECH2_PLATFORM_CAP_OVERLAY) != 0ull, "online_has_overlay");
    SetBound(online_has_addons, (scaps & FNTECH2_ONLINE_CAP_ADDONS) != 0ull, "online_has_addons");

    if (!any_loaded && mp_tab == 3) {
        SetBound(mp_tab, 0, "mp_tab");
    }
    if ((!any_loaded || !online_has_addons) && mods_tab == 1) {
        SetBound(mods_tab, 0, "mods_tab");
    }

    std::string p_lbl = "Platform: Offline";
    if (snap.platform_loaded) {
        if (snap.platform_logged_on && !snap.persona_name.empty()) {
            p_lbl = "Platform: " + snap.persona_name;
        } else if (snap.platform_logged_on) {
            p_lbl = "Platform: Connected";
        } else {
            p_lbl = "Platform: Signed Out";
        }
    }
    SetBound(online_platform_label, p_lbl, "online_platform_label");

    std::string s_lbl = "Crossplay: Offline";
    if (snap.service_loaded) {
        if (snap.signed_in) {
            s_lbl = snap.crossplay_enabled ? "Crossplay: Online" : "Online Session: Connected";
            if (!snap.platform_tag.empty()) s_lbl += " (" + snap.platform_tag + ")";
        } else {
            s_lbl = "Crossplay: Signed Out";
        }
    }
    SetBound(online_session_label, s_lbl, "online_session_label");

    std::string badge;
    if (any_loaded) {
        const std::string &who = !snap.display_name.empty() ? snap.display_name : snap.persona_name;
        if (!who.empty()) badge = who + "  \xC2\xB7  ";
        badge += snap.signed_in ? (snap.crossplay_enabled ? "Crossplay Online" : "Online")
                                : (snap.platform_logged_on ? "Platform Ready" : "Online Services");
    }
    SetBound(online_title_badge, badge, "online_title_badge");

    SetBound(online_room_code, snap.active_room_code, "online_room_code");
    SetBound(online_voice_label, std::string(snap.voice_transmitting ? "Mic: Live" : "Mic: Muted"), "online_voice_label");

    if (snap.in_lobby) {
        std::string lt = !snap.active_server_name.empty() ? snap.active_server_name : "Active Online Lobby";
        SetBound(online_active_lobby_title, lt, "online_active_lobby_title");
        std::string lm;
        if (!snap.active_map.empty()) lm += "Map: " + snap.active_map;
        if (!snap.active_gametype.empty()) {
            if (!lm.empty()) lm += "  |  ";
            lm += snap.active_gametype;
        }
        if (snap.active_max_players > 0) {
            if (!lm.empty()) lm += "  |  ";
            lm += std::to_string(snap.active_players) + "/" + std::to_string(snap.active_max_players) + " players";
        }
        if (snap.is_lobby_host) {
            if (!lm.empty()) lm += "  |  ";
            lm += "Host";
        }
        SetBound(online_active_lobby_meta, lm, "online_active_lobby_meta");
    } else {
        SetBound(online_active_lobby_title, std::string("Active Lobby"), "online_active_lobby_title");
        SetBound(online_active_lobby_meta, std::string(), "online_active_lobby_meta");
    }

    if (!fetch_lists) return;

    if (any_loaded && docs.count("multiplayer")) {
        EnsureOnlineMpSlots();
        if (online_can_search_lobbies && host.online_fetch_lobbies) {
            online_lobbies = host.online_fetch_lobbies();
        } else {
            online_lobbies.clear();
        }
        if (online_in_lobby && host.online_fetch_lobby_members) {
            online_members = host.online_fetch_lobby_members();
        } else {
            online_members.clear();
        }
        if (online_has_friends && host.online_fetch_friends) {
            online_friends = host.online_fetch_friends();
        } else {
            online_friends.clear();
        }
        if (SyncOnlineLobbySlots() | SyncOnlineMemberSlots() | SyncOnlineFriendSlots()) {
            dirty_layout = true;
        }
    }

    if (online_has_addons && docs.count("mods")) {
        EnsureOnlineAddonSlots();
        if (host.online_fetch_addons) {
            online_addons = host.online_fetch_addons();
        } else {
            online_addons.clear();
        }
        if (SyncOnlineAddonSlots()) {
            dirty_layout = true;
        }
    }
}

void RmlRuntime::Impl::StepHostField(const std::string &field, int delta)
{
    if (field == "rules") {
        const int n = std::max(1, gametype_count);
        int next = (host_rules + delta) % n;
        if (next < 0) next += n;
        host_rules = next;
        const char *lbl = (ui_spec && ui_spec->gametype_labels[host_rules])
                          ? ui_spec->gametype_labels[host_rules] : "Deathmatch";
        SetBound(host_rules_label, std::string(lbl), "host_rules_label");
    } else if (field == "map" && !all_maps.empty()) {
        int cur_idx = 0;
        for (size_t i = 0; i < all_maps.size(); ++i) {
            if (EqualsIcase(all_maps[i].bsp, host_map)) {
                cur_idx = static_cast<int>(i);
                break;
            }
        }
        int next = (cur_idx + delta) % static_cast<int>(all_maps.size());
        if (next < 0) next += static_cast<int>(all_maps.size());
        SetBound(host_map, all_maps[static_cast<size_t>(next)].bsp, "host_map");
        prev_host_map = host_map;
        UpdateMapPreviewByBsp(host_map, true);
    } else if (field == "maxclients") {
        SetBound(host_maxclients, std::clamp(host_maxclients + delta, 2, 32), "host_maxclients");
    } else if (field == "fraglimit") {
        host_fraglimit = std::clamp(host_fraglimit + delta, 0, 200);
        SetBound(host_fraglimit_label, host_fraglimit <= 0 ? std::string("Unlimited") : std::to_string(host_fraglimit), "host_fraglimit_label");
        SetCvar("fraglimit", std::to_string(host_fraglimit).c_str());
    } else if (field == "timelimit") {
        host_timelimit = std::clamp(host_timelimit + delta, 0, 120);
        SetBound(host_timelimit_label, host_timelimit <= 0 ? std::string("Unlimited") : (std::to_string(host_timelimit) + " min"), "host_timelimit_label");
        SetCvar("timelimit", std::to_string(host_timelimit).c_str());
    } else if (field == "bots") {
        SetBound(host_bots, std::clamp(host_bots + delta, 0, 16), "host_bots");
    } else if (field == "bot_skill") {
        static const char *const kBotSkills[] = {
            "Novice (1)", "Casual (2)", "Veteran (3)", "Hardcore (4)", "Nightmare (5)"
        };
        SetBound(host_bot_skill, std::clamp(host_bot_skill + delta, 1, 5), "host_bot_skill");
        SetBound(host_bot_skill_label, std::string(kBotSkills[host_bot_skill - 1]), "host_bot_skill_label");
    } else if (field == "bot_autofill") {
        host_bot_autofill = std::clamp(host_bot_autofill + delta, 0, 16);
        std::string lbl = (host_bot_autofill <= 0) ? "Off" : (std::to_string(host_bot_autofill) + " players");
        SetBound(host_bot_autofill_label, lbl, "host_bot_autofill_label");
    } else if (field == "comp_ruleset") {
        static const char *const kRules[] = { "Open", "Standard", "Strict" };
        int next = (host_comp_ruleset + delta) % 3;
        if (next < 0) next += 3;
        host_comp_ruleset = next;
        SetBound(host_comp_ruleset_label, std::string(kRules[next]), "host_comp_ruleset_label");
    } else if (field == "antilag") {
        host_antilag = !host_antilag;
        SetBound(host_antilag_label, std::string(host_antilag ? "On (200ms max)" : "Off"), "host_antilag_label");
    } else if (field == "lobby_access") {
        static const char *const kAccess[] = { "Local Only", "Public", "Friends Only", "Private" };
        int next = (host_lobby_access + delta) % 4;
        if (next < 0) next += 4;
        SetBound(host_lobby_access, next, "host_lobby_access");
        SetBound(host_lobby_access_label, std::string(kAccess[next]), "host_lobby_access_label");
    } else if (field == "lobby_crossplay") {
        SetBound(host_lobby_crossplay, !host_lobby_crossplay, "host_lobby_crossplay");
        SetBound(host_lobby_crossplay_label, std::string(host_lobby_crossplay ? "Enabled" : "Platform Only"), "host_lobby_crossplay_label");
    }
}

void RmlRuntime::Impl::RefreshStorageInfo()
{
    std::string mode = "normal";
    std::string cache_sum = "0 cache file(s) (0 B)";
    std::vector<StorageRowView> rows;
    if (host.fetch_storage_info) {
        rows = host.fetch_storage_info(mode, cache_sum);
    }
    SetBound(storage_mode_label, mode, "storage_mode_label");
    SetBound(storage_cache_summary, cache_sum, "storage_cache_summary");
    storage_rows = std::move(rows);
    // Only the storage tab needs these controls. Recreate them on demand
    // if a theme change released the hidden rows.
    auto it = docs.find("settings");
    if (!storage_slots[0].row && it != docs.end() && !storage_rows.empty()) {
        if (Rml::Element *host_el = it->second->GetElementById("storage-slot-host")) {
            std::string html;
            html.reserve(kMaxStorageSlots * 384);
            for (size_t i = 0; i < kMaxStorageSlots; ++i) {
                char buf[512];
                std::snprintf(buf, sizeof(buf),
                    "<div id=\"st_%zu\" class=\"setting-row hidden\">"
                    "<div class=\"setting-info\">"
                    "<div id=\"st_%zu_l\" class=\"setting-label\"></div>"
                    "<div id=\"st_%zu_p\" class=\"setting-desc\"></div>"
                    "</div>"
                    "<div class=\"setting-controls\">"
                    "<div id=\"st_%zu_s\" class=\"setting-val\"></div>"
                    "<div class=\"btn btn-sm\" data-event-click=\"open_storage_slot(%zu)\">Open</div>"
                    "</div></div>",
                    i, i, i, i, i);
                html += buf;
            }
            host_el->SetInnerRML(html);
            for (size_t i = 0; i < kMaxStorageSlots; ++i) {
                auto &s = storage_slots[i];
                s = StorageSlotDom{};
                const SettingsSlotElements slot(host_el, "st_" + std::to_string(i));
                s.row = slot.row;
                s.label = slot.Text("_l");
                s.path = slot.Text("_p");
                s.size = slot.Text("_s");
            }
        }
    }
    SyncStorageSlots();
    dirty_layout = true;
}

std::string RmlRuntime::Impl::CurrentSettingValue(const SettingDef &def) const
{
    if (std::strcmp(def.key, "vid_fullscreen") == 0) {
        int mode = std::atoi(EffectiveCvar("vid_fullscreen", "0").c_str());
        if (mode >= 2) return "2";
        if (mode == 1 || mode < 0) return "1";
        return "0";
    }
    if (std::strcmp(def.key, "vid_resolution") == 0) {
        int mode = std::atoi(EffectiveCvar("vid_fullscreen", "0").c_str());
        if (mode == 1 || mode < 0) return "desktop";
        if (mode >= 2) return std::to_string(mode);
        return ExtractGeometrySize(EffectiveCvar("vid_geometry", ""), width, height);
    }
    if (std::strcmp(def.key, "ui_theme") == 0) {
        return GetCvar("ui_theme", "auto");
    }
    for (size_t i = 0; i < tx.count; ++i) {
        if (std::strcmp(tx.entries[i].cvar_name, def.key) == 0)
            return tx.entries[i].new_value;
    }
    if (std::strcmp(def.key, "al_device") == 0 ||
        std::strcmp(def.key, "s_alHrtfId") == 0) {
        return host.get_cvar ? host.get_cvar(def.key) : std::string();
    }
    return GetCvar(def.key, def.choices.empty() ? "" : def.choices[0].first);
}

void RmlRuntime::Impl::RebuildSettingsGroup(int group, bool force)
{
    const bool searching = (group == 0);
    if (!searching && (group < 1 || group > 6)) return;
    if (searching && settings_filter.empty()) return;
    if (EnsureSettingSlotGroup(static_cast<size_t>(group))) {
        force = true;
    }

    presets_host_t ph = MakePresetsHost();
    presets_host_t eff_ph = MakeEffectivePresetsHost();
    experience_preset_t pid = Presets_FindByKey(preset_key.c_str());
    if (pid == PRESET_INVALID) pid = PRESET_BALANCED;
    const fntech2_ui_caps_t profile_caps = ui_spec ? ui_spec->caps : FNTECH2_UICAP_NONE;

    auto &rows = tab_settings[group];
    size_t count = 0;
    bool changed = force || !tab_populated[group];
    const std::string &active_subcat = tab_subcats[group];
    for (const auto &def : GetSettingDefs()) {
        if (!searching && def.tab != group) continue;
        if (!searching && active_subcat != "all" && def.subcat && active_subcat != def.subcat) continue;
        if (!IsSettingVisibleForCaps(def, profile_caps)) continue;
        const char *label = cap_career && !strcmp(def.key, "s_volume") ? "Effects Volume" : def.label;
        if (searching && !ContainsIcase(label, settings_filter) &&
            !ContainsIcase(def.desc, settings_filter) &&
            !ContainsIcase(def.key, settings_filter)) {
            continue;
        }
        if (count == rows.size()) rows.emplace_back();
        auto &row = rows[count++];
        const char *reason = "";
        const bool enabled = Settings_EvaluateDependencyWithHost(def.dep, &eff_ph, &reason);
        const bool is_dynamic_choice =
            (std::strcmp(def.key, "ui_theme") == 0 ||
             std::strcmp(def.key, "al_device") == 0 ||
             std::strcmp(def.key, "s_alHrtfId") == 0 ||
             std::strcmp(def.key, "vid_display") == 0 ||
             std::strcmp(def.key, "vid_resolution") == 0 ||
             std::strcmp(def.key, "in_gamepadIndex") == 0);

        // Check live inputs on every visit, but keep unchanged labels and
        // preset comparisons. Device lists and staged display values can
        // change even when the underlying cvar does not.
        const bool cacheable = !is_dynamic_choice && !tx.count && std::strcmp(def.key, "vid_fullscreen") != 0;
        std::string cur;
        if (cacheable) {
            auto raw = GetCvar(def.key, "");
            if (row.definition == &def && row.preset == pid && row.enabled == enabled && row.raw_value == raw)
                continue;
            row.definition = &def;
            row.preset = pid;
            row.raw_value = raw;
            cur = raw.empty() && !def.choices.empty() ? def.choices.front().first : std::move(raw);
        } else {
            row.definition = nullptr;
            cur = CurrentSettingValue(def);
        }
        changed = true;
        row.key = def.key;
        row.label = label;
        row.enabled = enabled;
        row.desc = !enabled && reason && reason[0] ? reason : def.desc;
        row.modified = Presets_IsRowModifiedWithHost(pid, def.key, &ph);
        row.value_label = cur;
        bool matched = false;
        if (!is_dynamic_choice) {
            for (const auto &ch : def.choices) {
                if (EqualsIcase(cur, ch.first)) {
                    row.value_label = ch.second;
                    matched = true;
                    break;
                }
            }
            if (!matched && !cur.empty() && !def.choices.empty()) {
                char *endp = nullptr;
                double v = std::strtod(cur.c_str(), &endp);
                if (endp && *endp == '\0') {
                    for (const auto &ch : def.choices) {
                        char *cend = nullptr;
                        double cv = std::strtod(ch.first, &cend);
                        if (cend && *cend == '\0' && std::fabs(v - cv) < 0.005) {
                            row.value_label = ch.second;
                            break;
                        }
                    }
                }
            }
        } else {
            auto choices = ChoicesForSetting(def, cur);
            for (const auto &ch : choices) {
                if (EqualsIcase(cur, ch.first)) {
                    row.value_label = ch.second;
                    matched = true;
                    break;
                }
            }
            if (!matched && !cur.empty() && !choices.empty()) {
                char *endp = nullptr;
                double v = std::strtod(cur.c_str(), &endp);
                if (endp && *endp == '\0') {
                    for (const auto &ch : choices) {
                        char *cend = nullptr;
                        double cv = std::strtod(ch.first.c_str(), &cend);
                        if (cend && *cend == '\0' && std::fabs(v - cv) < 0.005) {
                            row.value_label = ch.second;
                            matched = true;
                            break;
                        }
                    }
                }
            }
            if (!matched && std::strcmp(def.key, "vid_resolution") == 0 && !choices.empty()) {
                row.value_label = choices[0].second;
            }
        }
    }

    if (changed || rows.size() != count) {
        rows.resize(count);
        tab_populated[group] = true;
        SyncSettingsGroupSlots(group);
        dirty_layout = true;
    }
}

void RmlRuntime::Impl::SelectSettingsTab(int tab)
{
    SetBound(bind_capture_active, false, "bind_capture_active");
    SetBound(settings_filter, std::string(), "settings_filter");
    settings_tab = tab;
    RefreshSettingsTab();
    dirty_layout = true;
}

void RmlRuntime::Impl::RefreshSettingsTab()
{
    // Idle prefetch builds rows without querying live devices. Refresh on
    // activation even if the slots for this tab have already been filled.
    switch (settings_tab) {
    case 1: RefreshDisplayList(); break;
    case 3: RefreshAudioStatus(); break;
    case 4: RefreshGamepadStatus(true); break;
    case 7: RefreshStorageInfo(); break;
    case 8: RebuildKeyBinds(); break;
    }
    RebuildSettingsRows();
}

void RmlRuntime::Impl::RebuildSettingsRows()
{
    const bool query_changed = settings_filter != prev_settings_filter;
    if (query_changed) {
        prev_settings_filter = settings_filter;
        tab_offsets[0] = 0;
    }
    SyncSettingsTabVisibility();
    if (!settings_filter.empty()) {
        // A case-only edit can reset the page without changing the result set.
        RebuildSettingsGroup(0, query_changed);
    } else if (settings_tab >= 1 && settings_tab <= 6) {
        RebuildSettingsGroup(settings_tab, false);
    }
}

void RmlRuntime::Impl::UpdateMapPreviewByBsp(const std::string &bsp, bool for_host)
{
    std::string found_title = bsp;
    std::string found_types;
    std::string found_ls;

    for (const auto &m : all_maps) {
        if (EqualsIcase(m.bsp, bsp)) {
            found_title = m.title.empty() ? m.bsp : m.title;
            found_types = m.types;
            found_ls = m.levelshot;
            break;
        }
    }

    if (for_host) {
        SetBound(host_map_title, found_title, "host_map_title");
        SetBound(host_map_types, found_types, "host_map_types");
        SetBound(host_map_levelshot, found_ls, "host_map_levelshot");
        SetBound(host_map_has_levelshot, !found_ls.empty(), "host_map_has_levelshot");
    } else {
        SetBound(selected_map_bsp, bsp, "selected_map_bsp");
        SetBound(selected_map_title, found_title, "selected_map_title");
        SetBound(selected_map_types, found_types, "selected_map_types");
        SetBound(selected_map_levelshot, found_ls, "selected_map_levelshot");
        SetBound(selected_map_has_levelshot, !found_ls.empty(), "selected_map_has_levelshot");
    }
}

void RmlRuntime::Impl::RebuildMapsWindow()
{
    if (maps_filter_dirty) {
        filtered_maps.clear();
        filtered_maps.reserve(all_maps.size());
        for (size_t i = 0; i < all_maps.size(); ++i) {
            const auto &m = all_maps[i];
            if (!MapMatchesModeFilter(m, maps_mode_filter)) continue;
            if (ContainsIcase(m.title, maps_filter) || ContainsIcase(m.bsp, maps_filter) ||
                ContainsIcase(m.types, maps_filter))
                filtered_maps.push_back(i);
        }
        maps_filter_dirty = false;
    }
    int total = static_cast<int>(filtered_maps.size());
    maps_list.Clamp(total, static_cast<int>(kMaxVisibleRows));

    vis_maps.clear();
    vis_maps.reserve(kMaxVisibleRows);
    for (int i = maps_list.offset; i < total && vis_maps.size() < kMaxVisibleRows; ++i)
        vis_maps.push_back(all_maps[filtered_maps[static_cast<size_t>(i)]]);

    bool need_layout = SyncMapSlots();

    if (!vis_maps.empty()) {
        if (selected_map_bsp.empty())
            UpdateMapPreviewByBsp(vis_maps[0].bsp, false);
    } else if (!selected_map_bsp.empty()) {
        UpdateMapPreviewByBsp("", false);
    }

    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d maps", total);
    SetBound(maps_total_label, std::string(buf), "maps_total_label");
    need_layout |= maps_list.UpdateWindowLabel(total, static_cast<int>(vis_maps.size()), maps_window_label);
    if (need_layout) dirty_layout = true;
}

void RmlRuntime::Impl::RebuildServersWindow()
{
    if (servers_filter_dirty) {
        filtered_servers.clear();
        filtered_servers.reserve(all_servers.size());
        for (size_t i = 0; i < all_servers.size(); ++i) {
            const auto &s = all_servers[i];
            if (srv_non_empty && s.num_players <= 0) continue;
            if (srv_not_full && s.max_players > 0 && s.num_players >= s.max_players) continue;
            if (srv_no_password && s.needpass >= 1) continue;
            if (srv_low_ping && s.ping > 100) continue;
            if (srv_compat_only && !s.profile_compat) continue;
            if (!servers_filter.empty() &&
                !ContainsIcase(s.name, servers_filter) &&
                !ContainsIcase(s.map, servers_filter) &&
                !ContainsIcase(s.mod, servers_filter) &&
                !ContainsIcase(s.roster, servers_filter) &&
                !ContainsIcase(s.address, servers_filter))
                continue;
            filtered_servers.push_back(i);
        }
        std::sort(filtered_servers.begin(), filtered_servers.end(),
                  [this](size_t ia, size_t ib) {
                      const ServerItem &a = all_servers[ia];
                      const ServerItem &b = all_servers[ib];
                      if (a.num_players != b.num_players) return a.num_players > b.num_players;
                      return a.ping < b.ping;
                  });
        servers_filter_dirty = false;
    }

    int total = static_cast<int>(filtered_servers.size());
    servers_list.Clamp(total, static_cast<int>(kMaxVisibleRows));

    vis_servers.clear();
    vis_servers.reserve(kMaxVisibleRows);
    for (int i = servers_list.offset; i < total && vis_servers.size() < kMaxVisibleRows; ++i)
        vis_servers.push_back(all_servers[filtered_servers[static_cast<size_t>(i)]]);

    if (!vis_servers.empty() && !selected_server_valid) {
        const auto &sv = vis_servers[0];
        SetBound(selected_server_addr, sv.address, "selected_server_addr");
        SetBound(selected_server_title, sv.name, "selected_server_title");
        std::string meta = sv.address + "  |  Mod: " + (sv.mod.empty() ? "baseq2" : sv.mod) +
                           "  |  Map: " + sv.map + "  |  " + sv.players +
                           "  |  " + std::to_string(sv.ping) + " ms";
        if (!sv.ruleset.empty()) meta += "  |  Ruleset: " + sv.ruleset;
        if (sv.anticheat >= 2) meta += "  |  [AC]";
        if (sv.needpass >= 1) meta += "  |  [PW]";
        SetBound(selected_server_meta, meta, "selected_server_meta");
        SetBound(selected_server_roster,
                 sv.roster.empty() ? std::string("No active players reported") : sv.roster,
                 "selected_server_roster");
        SetBound(selected_server_rules,
                 sv.rules_summary.empty() ? std::string("Standard serverinfo") : sv.rules_summary,
                 "selected_server_rules");
        SetBound(selected_server_valid, true, "selected_server_valid");
        SetBound(selected_server_full, sv.max_players > 0 && sv.num_players >= sv.max_players, "selected_server_full");
        SetBound(direct_connect_addr, sv.address, "direct_connect_addr");
    }

    bool need_layout = SyncServerSlots();

    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d servers", total);
    SetBound(servers_total_label, std::string(buf), "servers_total_label");
    need_layout |= servers_list.UpdateWindowLabel(total, static_cast<int>(vis_servers.size()), servers_window_label);
    if (need_layout) dirty_layout = true;
}

void RmlRuntime::Impl::RebuildDemosWindow()
{
    if (demos_filter_dirty) {
        filtered_demos.clear();
        filtered_demos.reserve(all_demos.size());
        for (size_t i = 0; i < all_demos.size(); ++i) {
            if (ContainsIcase(all_demos[i].name, demos_filter))
                filtered_demos.push_back(i);
        }
        demos_filter_dirty = false;
    }
    int total = static_cast<int>(filtered_demos.size());
    demos_list.Clamp(total, static_cast<int>(kMaxVisibleRows));

    vis_demos.clear();
    vis_demos.reserve(kMaxVisibleRows);
    for (int i = demos_list.offset; i < total && vis_demos.size() < kMaxVisibleRows; ++i)
        vis_demos.push_back(all_demos[filtered_demos[static_cast<size_t>(i)]]);

    bool need_layout = SyncDemoSlots();

    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d demos", total);
    SetBound(demos_total_label, std::string(buf), "demos_total_label");
    need_layout |= demos_list.UpdateWindowLabel(total, static_cast<int>(vis_demos.size()), demos_window_label);
    if (need_layout) dirty_layout = true;
}

void RmlRuntime::Impl::RefreshScreenData(const std::string &screen)
{
    RefreshCoreState();
    if (screen == "settings") {
        RefreshSettingsTab();
    } else if (screen == "campaigns") {
        if (cap_player_class_h2) {
            const int max_cls = (ui_spec && (ui_spec->caps & FNTECH2_UICAP_H2_SIXTH_CLASS)) ? 6 : 5;
            int cls = std::clamp(std::atoi(GetCvar("cl_playerclass", "1").c_str()), 1, max_cls);
            SetBound(player_h2_class_id, cls, "player_h2_class_id");
            SetBound(player_h2_class_name, std::string(Com_GameUI_HexenClassName(cls)), "player_h2_class_name");
            RefreshSkillLabels();
        }
        if (host.fetch_episodes) {
            episodes = host.fetch_episodes();
            SyncEpisodeSlots();
        }
        if (all_maps.empty() && host.fetch_maps) {
            all_maps = host.fetch_maps();
            maps_filter_dirty = true;
        }
        RebuildMapsWindow();
    } else if (screen == "multiplayer") {
        static const char *const kBotSkills[] = {
            "Novice (1)", "Casual (2)", "Veteran (3)", "Hardcore (4)", "Nightmare (5)"
        };
        std::string nextMap = GetCvar("_ui_nextserver", "");
        if (!nextMap.empty()) {
            SetBound(host_map, nextMap, "host_map");
        } else if (ui_spec && ui_spec->default_mp_map && ui_spec->default_mp_map[0] && host_map.empty()) {
            SetBound(host_map, std::string(ui_spec->default_mp_map), "host_map");
        }

        std::string hn = GetCvar("hostname", "fnTech2 Server");
        SetBound(host_hostname, hn, "host_hostname");
        prev_host_hostname = hn;

        int fl = std::clamp(std::atoi(GetCvar("fraglimit", "20").c_str()), 0, 200);
        host_fraglimit = fl;
        SetBound(host_fraglimit_label, fl <= 0 ? std::string("Unlimited") : std::to_string(fl), "host_fraglimit_label");

        int tl = std::clamp(std::atoi(GetCvar("timelimit", "15").c_str()), 0, 120);
        host_timelimit = tl;
        SetBound(host_timelimit_label, tl <= 0 ? std::string("Unlimited") : (std::to_string(tl) + " min"), "host_timelimit_label");

        SyncDmFlagsFromInt(std::atoi(GetCvar("dmflags", "16").c_str()));

        const int gt_count = (ui_spec && ui_spec->gametype_count > 0) ? ui_spec->gametype_count : 1;
        std::string rstr = GetCvar("_ui_start_rules", "");
        int rIdx = std::clamp(host_rules, 0, gt_count - 1);
        if (!rstr.empty() && ui_spec) {
            for (int i = 0; i < gt_count; ++i) {
                if (ui_spec->gametype_keys[i] && EqualsIcase(rstr, ui_spec->gametype_keys[i])) {
                    rIdx = i;
                    break;
                }
            }
        }
        host_rules = rIdx;
        const char *rlbl = (ui_spec && ui_spec->gametype_labels[rIdx]) ? ui_spec->gametype_labels[rIdx] : "Deathmatch";
        SetBound(host_rules_label, std::string(rlbl), "host_rules_label");

        int mc = std::atoi(GetCvar("maxclients", "8").c_str());
        if (mc >= 2 && mc <= 32) SetBound(host_maxclients, mc, "host_maxclients");
        int bc = std::clamp(std::atoi(GetCvar("bot_startCount", "4").c_str()), 0, 16);
        SetBound(host_bots, bc, "host_bots");
        int bs = std::clamp(static_cast<int>(std::lround(std::atof(GetCvar("bot_skill", "3").c_str()))), 1, 5);
        SetBound(host_bot_skill, bs, "host_bot_skill");
        SetBound(host_bot_skill_label, std::string(kBotSkills[bs - 1]), "host_bot_skill_label");
        int af = std::clamp(std::atoi(GetCvar("bot_minClients", "0").c_str()), 0, 16);
        host_bot_autofill = af;
        SetBound(host_bot_autofill_label, af <= 0 ? std::string("Off") : (std::to_string(af) + " players"), "host_bot_autofill_label");
        {
            std::string rs = GetCvar("sv_comp_ruleset", "open");
            if (EqualsIcase(rs, "strict")) { host_comp_ruleset = 2; SetBound(host_comp_ruleset_label, std::string("Strict"), "host_comp_ruleset_label"); }
            else if (EqualsIcase(rs, "standard")) { host_comp_ruleset = 1; SetBound(host_comp_ruleset_label, std::string("Standard"), "host_comp_ruleset_label"); }
            else { host_comp_ruleset = 0; SetBound(host_comp_ruleset_label, std::string("Open"), "host_comp_ruleset_label"); }
            host_antilag = (std::atoi(GetCvar("sv_antilag", "0").c_str()) != 0);
            SetBound(host_antilag_label, std::string(host_antilag ? "On (200ms max)" : "Off"), "host_antilag_label");
        }

        if (all_maps.empty() && host.fetch_maps) {
            all_maps = host.fetch_maps();
            maps_filter_dirty = true;
        }
        UpdateMapPreviewByBsp(host_map, true);
        prev_host_map = host_map;
        RefreshFavorites();
        if (cap_online_services) {
            RefreshOnlineState(true);
        }
        if (all_servers.empty() && host.request_server_refresh) host.request_server_refresh();
        RebuildServersWindow();
    } else if (screen == "saves") {
        if (host.fetch_saves) {
            vis_saves = host.fetch_saves();
            if (cap_career && !load_only) {
                vis_saves.erase(std::remove_if(vis_saves.begin(), vis_saves.end(), [](const SaveItem &s) {
                    return s.slot != "..." && (!s.writable || s.slot == "quick");
                }), vis_saves.end());
            }
            for (auto &sv : vis_saves) {
                if (sv.label.empty())
                    sv.label = sv.slot;
            }
            if (SyncSaveSlots()) dirty_layout = true;
        }
    } else if (screen == "demos") {
        if (host.get_demo_status) {
            DemoStatus ds = host.get_demo_status();
            SetBound(demo_recording, ds.recording, "demo_recording");
            SetBound(demo_playing, ds.playing, "demo_playing");
            SetBound(demo_paused, ds.paused, "demo_paused");
        }
        if (all_demos.empty() && host.fetch_demos) {
            all_demos = host.fetch_demos();
            demos_filter_dirty = true;
        }
        RebuildDemosWindow();
    } else if (screen == "mods") {
        if (host.fetch_mods) {
            vis_mods = host.fetch_mods();
            if (SyncModSlots()) dirty_layout = true;
        }
        if (cap_online_services) {
            RefreshOnlineState(true);
        }
    } else if (screen == "player") {
        std::string nm = GetCvar("name", "Player");
        SetBound(player_name, nm, "player_name");
        prev_player_name = nm;

        if (cap_player_model_3d) {
            std::string sk = GetCvar("skin", "male/grunt");
            size_t slash = sk.find('/');
            if (slash != std::string::npos) {
                SetBound(player_model, sk.substr(0, slash), "player_model");
                SetBound(player_skin, sk.substr(slash + 1), "player_skin");
            }
            if (host.fetch_player_models) player_models = host.fetch_player_models();
            if (host.fetch_player_skins) player_skins = host.fetch_player_skins(player_model);

            std::string g = ToLowerAscii(GetCvar("gender", "male"));
            if (g != "female" && g != "none" && g != "neutral") g = "male";
            SetBound(player_gender, g == "female" ? std::string("Female") : (g == "male" ? std::string("Male") : std::string("Neutral")), "player_gender");

            bool vw = std::atoi(GetCvar("cl_vwep", "1").c_str()) != 0;
            SetBound(player_vwep_label, vw ? std::string("On") : std::string("Off"), "player_vwep_label");
        }

        if (cap_player_colors_q1) {
            std::string top_s = GetCvar("topcolor", "");
            std::string bot_s = GetCvar("bottomcolor", "");
            int top = 0, bot = 0;
            if (!top_s.empty() || !bot_s.empty()) {
                top = std::atoi(top_s.c_str());
                bot = std::atoi(bot_s.c_str());
            } else {
                int packed = std::atoi(GetCvar("_cl_color", "0").c_str());
                top = (packed >> 4) & 15;
                bot = packed & 15;
            }
            player_q1_shirt = std::clamp(top, 0, 13);
            player_q1_pants = std::clamp(bot, 0, 13);
            SetBound(player_q1_shirt_label, std::string(kQ1Colors[player_q1_shirt].name), "player_q1_shirt_label");
            SetBound(player_q1_pants_label, std::string(kQ1Colors[player_q1_pants].name), "player_q1_pants_label");
            SetBound(player_q1_shirt_hex, std::string(kQ1Colors[player_q1_shirt].hex), "player_q1_shirt_hex");
            SetBound(player_q1_pants_hex, std::string(kQ1Colors[player_q1_pants].hex), "player_q1_pants_hex");
        }

        if (cap_player_class_h2) {
            const int max_cls = (ui_spec && (ui_spec->caps & FNTECH2_UICAP_H2_SIXTH_CLASS)) ? 6 : 5;
            int cls = std::clamp(std::atoi(GetCvar("cl_playerclass", "1").c_str()), 1, max_cls);
            SetBound(player_h2_class_id, cls, "player_h2_class_id");
            SetBound(player_h2_class_name, std::string(Com_GameUI_HexenClassName(cls)), "player_h2_class_name");
            std::string rel = "gfx/menu/netp" + std::to_string(std::clamp(cls, 1, 5)) + ".lmp";
            bool has_p = host.vfs_file_exists ? host.vfs_file_exists(rel) : false;
            SetBound(player_h2_has_portrait, has_p, "player_h2_has_portrait");
            SetBound(player_h2_portrait_src, has_p ? ("/" + rel) : std::string(), "player_h2_portrait_src");
            RefreshSkillLabels();
        }

        player_hand = std::atoi(GetCvar("hand", "0").c_str());
        const char *hl = (player_hand == 1) ? "Left" : ((player_hand == 2) ? "Center" : "Right");
        SetBound(player_hand_label, std::string(hl), "player_hand_label");
        SetBound(player_rail_color, GetCvar("cl_railcore_color", "blue"), "player_rail_color");
        SetBound(player_rail_spiral_color, GetCvar("cl_railspiral_color", "blue"), "player_rail_spiral_color");
    } else if (screen == "hud_editor") {
        if (!hud_editor.active)
            OpenHudEditorSession();
        SyncHudEditorView();
    }

    UpdateShellPromptForScreen();
}

void RmlRuntime::Impl::RefreshCareerControls()
{
    auto percent = [](const std::string &value, float maximum) {
        const float v = std::strtof(value.c_str(), nullptr);
        const float fraction = std::isfinite(v) ? std::clamp(v / maximum, 0.0f, 1.0f) : 0.0f;
        return std::to_string(std::lround(fraction * 100)) + "%";
    };
    if (career_page == "sound") {
        SetBound(career_effects, percent(GetCvar("s_volume"), 1.f), "career_effects");
        SetBound(career_music, percent(GetCvar("ogg_volume"), 1.f), "career_music");
    } else if (career_page == "controls") {
        const auto sensitivity = GetCvar("sensitivity", "3");
        SetBound(career_sensitivity, sensitivity, "career_sensitivity");
        SetBound(career_sensitivity_bar, percent(sensitivity, 10.f), "career_sensitivity_bar");
        SetBound(career_invert, std::string(std::atoi(GetCvar("m_invert_y").c_str()) ? "On" : "Off"), "career_invert");
        SetBound(career_gamepad, std::string(std::atoi(GetCvar("in_gamepad").c_str()) ? "On" : "Off"), "career_gamepad");
    }
}

void RmlRuntime::Impl::HandleAction(const std::string &act)
{
    last_activity_sec = host.get_time_sec ? host.get_time_sec() : 0.0;
    const bool is_back = (act == "back" || act == "cancel_quit" || act == "cancel_save_modal" ||
                          act == "clear_settings_filter" || act == "clear_maps_filter" ||
                          act == "clear_servers_filter" || act == "clear_demos_filter");
    if (ui_spec) {
        PlayMenuSound(is_back ? ui_spec->menu_sound_back : ui_spec->menu_sound_select);
    }

    if (cap_career && (act == "career" || act == "options" || act == "credits" ||
                       act == "sound" || act == "controls")) {
        SetBound(career_page, act, "career_page");
        career_focus_pending = true;
        last_career_refresh_sec = -1.0;
        RefreshCareerControls();
        UpdateShellPromptForScreen();
    } else if (cap_career && act == "career_reset" && host.exec_cmd) {
        if (career_page == "sound") host.exec_cmd("reset s_volume; reset ogg_volume\n");
        if (career_page == "controls") host.exec_cmd("reset sensitivity; reset m_invert_y; reset in_gamepad\n");
        last_career_refresh_sec = -1.0;
    } else if (cap_career && (act == "load_game" || act == "save_game")) {
        if (act == "save_game" && !in_game) return;
        SetBound(load_only, act == "load_game", "load_only");
        SwitchScreen("saves", true);
    } else if (profile_key == "tfol" && (act == "commentary" || act == "gravitybone" ||
                                         act == "gravitybone_commentary")) {
        // Both stories run in the TFoL module. Set the mode before the
        // shipped alias spawns its first map, including when restarting.
        if (!host.exec_cmd) return;
        const char *cmd = act == "commentary" ? "set commentary 1; set skill 1; newgame\n" :
                          act == "gravitybone" ? "set commentary 0; set skill 1; gravitybonegame\n" :
                                                 "set commentary 1; set skill 1; gravitybonegame\n";
        host.exec_cmd(cmd);
        if (host.on_close_menu) host.on_close_menu();
    } else if (act == "resume") {
        if (host.on_close_menu) host.on_close_menu();
    } else if (act == "continue") {
        if (cap_skirmish_primary && (!ui_spec || !ui_spec->quick_start_cmd || !ui_spec->quick_start_cmd[0])) {
            SwitchScreen("multiplayer", true);
            return;
        }
        /* Prefer latest occupied save when configured for SP campaigns */
        if (ui_spec && ui_spec->prefer_latest_save_on_continue && cap_saves && host.fetch_saves && host.exec_cmd) {
            auto saves = host.fetch_saves();
            std::string chosen_slot;
            for (const auto &sv : saves) {
                if (sv.occupied && EqualsIcase(sv.slot, "quick")) {
                    chosen_slot = sv.slot;
                    break;
                }
            }
            if (chosen_slot.empty()) {
                for (const auto &sv : saves) {
                    if (sv.occupied && !sv.slot.empty()) {
                        chosen_slot = sv.slot;
                        break;
                    }
                }
            }
            if (!chosen_slot.empty()) {
                std::string safe = SanitizeCmdArg(chosen_slot);
                if (!safe.empty()) {
                    std::string cmd = "load \"" + safe + "\"\n";
                    host.exec_cmd(cmd.c_str());
                    if (host.on_close_menu) host.on_close_menu();
                    return;
                }
            }
        }
        if (host.exec_cmd) {
            if (cap_player_class_h2) {
                char cls_cmd[48];
                std::snprintf(cls_cmd, sizeof(cls_cmd), "set cl_playerclass %d\n", std::clamp(player_h2_class_id, 1, 6));
                host.exec_cmd(cls_cmd);
            }
            const char *cmd = (ui_spec && ui_spec->quick_start_cmd && ui_spec->quick_start_cmd[0])
                              ? ui_spec->quick_start_cmd : "newgame\n";
            host.exec_cmd(cmd);
        }
        if (host.on_close_menu) host.on_close_menu();
    } else if (act == "quicksave") {
        if (host.exec_cmd) host.exec_cmd("quicksave\n");
        SetBound(status_notice, std::string("Quicksave requested."), "status_notice");
        if (host.on_close_menu) host.on_close_menu();
    } else if (act == "quickload") {
        if (host.exec_cmd) host.exec_cmd("quickload\n");
        SetBound(status_notice, std::string("Quickload requested."), "status_notice");
        if (host.on_close_menu) host.on_close_menu();
    } else if (act == "restart_map") {
        if (host.exec_cmd) host.exec_cmd("restart\n");
        SetBound(status_notice, std::string("Restarting current level."), "status_notice");
        if (host.on_close_menu) host.on_close_menu();
    } else if (act == "launch_selected_map") {
        std::string safe_bsp = SanitizeCmdArg(selected_map_bsp);
        if (!safe_bsp.empty() && host.exec_cmd) {
            std::string cmd;
            if (cap_player_class_h2) {
                cmd += "set cl_playerclass " + std::to_string(std::clamp(player_h2_class_id, 1, 6)) + "; ";
            }
            cmd += "skill " + std::to_string(std::clamp(skill_level, 0, 3)) + "; deathmatch 0; coop 0; map \"" + safe_bsp + "\"\n";
            host.exec_cmd(cmd.c_str());
            if (host.on_close_menu) host.on_close_menu();
        }
    } else if (act == "toggle_gp_tester") {
        SetBound(gp_tester_open, !gp_tester_open, "gp_tester_open");
        if (gp_tester_open) RefreshGamepadStatus(true);
    } else if (act == "cancel_keybind") {
        SetBound(bind_capture_active, false, "bind_capture_active");
        SyncKeyBindSlots();
    } else if (act == "reset_default_binds") {
        SetBound(bind_capture_active, false, "bind_capture_active");
        if (host.reset_default_binds) host.reset_default_binds();
        else if (host.exec_cmd) host.exec_cmd("exec default.cfg\n");
        SetBound(status_notice, std::string("Restored default key bindings."), "status_notice");
        RebuildKeyBinds();
    } else if (act == "add_favorite" || act == "add_favorite_direct") {
        std::string raw = (act == "add_favorite_direct") ? direct_connect_addr : fav_new_addr;
        std::string safe = SanitizeCmdArg(raw);
        if (!safe.empty()) {
            bool dup = false;
            for (const auto &fe : fav_entries) {
                if (EqualsIcase(fe.second, safe)) { dup = true; break; }
            }
            if (dup) {
                SetBound(status_notice, "Already in Favorites: " + safe, "status_notice");
            } else {
                bool stored = false;
                for (int i = 0; i < static_cast<int>(kMaxFavSlots); ++i) {
                    char cname[16];
                    std::snprintf(cname, sizeof(cname), "adr%d", i);
                    if (GetCvar(cname, "").empty()) {
                        SetCvar(cname, safe.c_str());
                        stored = true;
                        break;
                    }
                }
                if (stored) {
                    SetBound(status_notice, "Saved favorite: " + safe, "status_notice");
                    if (act == "add_favorite") SetBound(fav_new_addr, std::string(), "fav_new_addr");
                    RefreshFavorites();
                } else {
                    SetBound(status_notice, std::string("Address book full (16/16). Remove a slot first."), "status_notice");
                }
            }
        }
    } else if (act == "demo_start_record") {
        std::string safe = SanitizeCmdArg(demo_record_name.empty() ? "demo1" : demo_record_name);
        if (!safe.empty() && host.exec_cmd) {
            std::string cmd = "record \"" + safe + "\"\n";
            host.exec_cmd(cmd.c_str());
            SetBound(status_notice, "Recording demo: " + safe, "status_notice");
            if (host.on_close_menu) host.on_close_menu();
        }
    } else if (act == "demo_stop_record") {
        if (host.exec_cmd) host.exec_cmd("stop\n");
        SetBound(status_notice, std::string("Stopped demo recording."), "status_notice");
        all_demos.clear();
        RefreshScreenData("demos");
    } else if (act == "demo_toggle_pause") {
        if (host.exec_cmd) host.exec_cmd("demo_pause\n");
        SetBound(status_notice, std::string("Toggled demo pause."), "status_notice");
        RefreshScreenData("demos");
    } else if (act == "return_base_game") {
        std::string safe_base = SanitizeCmdArg(base_game_dir);
        if (!safe_base.empty() && host.exec_cmd) {
            std::string cmd = "mod_switch \"" + safe_base + "\"\n";
            host.exec_cmd(cmd.c_str());
            SetBound(status_notice, "Returned to base game (" + safe_base + ").", "status_notice");
            RefreshScreenData("mods");
        }
    } else if (act == "cancel_save_modal") {
        SetBound(save_modal_open, false, "save_modal_open");
    } else if (act == "confirm_save_modal") {
        std::string modal_act = save_modal_action;
        std::string modal_slot = save_modal_slot;
        SetBound(save_modal_open, false, "save_modal_open");
        if (!modal_slot.empty() && host.exec_cmd) {
            std::string safe_slot = SanitizeCmdArg(modal_slot);
            if (!safe_slot.empty()) {
                if (modal_act == "delete") {
                    std::string cmd = "deletesave \"" + safe_slot + "\"\n";
                    host.exec_cmd(cmd.c_str());
                    SetBound(status_notice, "Deleted save slot '" + safe_slot + "'.", "status_notice");
                    RefreshScreenData("saves");
                } else if (modal_act == "overwrite") {
                    std::string cmd = "save \"" + safe_slot + "\"\n";
                    host.exec_cmd(cmd.c_str());
                    SetBound(status_notice, "Saved to slot '" + safe_slot + "'.", "status_notice");
                    if (host.on_close_menu) host.on_close_menu();
                }
            }
        }
    } else if (act == "disconnect") {
        if (host.exec_cmd) host.exec_cmd("disconnect\n");
        SetBound(status_notice, std::string("Disconnected to title."), "status_notice");
        RefreshCoreState();
    } else if (act == "switch_classic") {
        if (host.on_switch_classic) host.on_switch_classic();
    } else if (act == "prompt_quit") {
        SetBound(quit_modal_open, true, "quit_modal_open");
        career_focus_pending = cap_career;
        auto it = docs.find("title");
        if (it != docs.end() && it->second) TriggerModalEntrance(it->second);
    } else if (act == "cancel_quit") {
        SetBound(quit_modal_open, false, "quit_modal_open");
        career_focus_pending = cap_career;
    } else if (act == "confirm_quit") {
        if (host.exec_cmd) host.exec_cmd("quit\n");
    } else if (act == "open_hud_editor") {
        hud_editor.active = false;
        SwitchScreen("hud_editor", true);
    } else if (act == "back") {
        if (active_screen == "hud_editor") {
            hud_editor.active = false;
        }
        if (save_modal_open) {
            SetBound(save_modal_open, false, "save_modal_open");
        } else if (quit_modal_open) {
            SetBound(quit_modal_open, false, "quit_modal_open");
            career_focus_pending = cap_career;
        } else if (cap_career && active_screen == "title" && career_page != "main") {
            const bool options_child = career_page == "sound" || career_page == "controls";
            SetBound(career_page, std::string(career_page == "credits" ? "career" :
                     options_child ? "options" : "main"), "career_page");
            career_focus_pending = true;
            UpdateShellPromptForScreen();
        } else if (!screen_stack.empty()) {
            std::string prev = screen_stack.back();
            screen_stack.pop_back();
            SwitchScreen(prev, false);
        } else {
            if (host.on_close_menu) host.on_close_menu();
        }
    } else if (act == "preset_autodetect") {
        experience_preset_t rec = PRESET_INVALID;
        if (host.run_preset_autodetect && host.run_preset_autodetect(rec) && rec != PRESET_INVALID) {
            const preset_desc_t *desc = Presets_GetDesc(rec);
            SetBound(status_notice, std::string("Auto-detected GPU preset: ") + (desc ? desc->label : "Balanced"), "status_notice");
            RefreshScreenData(active_screen);
        } else {
            /* Truthful fallback: never synthesize fake discrete VRAM/GPU capabilities when
             * renderer hardware observation is unavailable. */
            SetBound(status_notice, std::string("Hardware auto-detect unavailable; choose a preset manually."), "status_notice");
            UpdateShellPromptForScreen();
        }
    } else if (act == "clear_settings_filter") {
        SetBound(settings_filter, std::string(), "settings_filter");
        RebuildSettingsRows();
    } else if (act == "clear_maps_filter") {
        SetBound(maps_filter, std::string(), "maps_filter");
        prev_maps_filter.clear();
        maps_list.offset = 0;
        maps_filter_dirty = true;
        RebuildMapsWindow();
    } else if (act == "clear_servers_filter") {
        SetBound(servers_filter, std::string(), "servers_filter");
        prev_servers_filter.clear();
        servers_list.offset = 0;
        servers_filter_dirty = true;
        RebuildServersWindow();
    } else if (act == "clear_demos_filter") {
        SetBound(demos_filter, std::string(), "demos_filter");
        prev_demos_filter.clear();
        demos_list.offset = 0;
        demos_filter_dirty = true;
        RebuildDemosWindow();
    } else if (act == "tx_apply") {
        presets_host_t ph = MakePresetsHost();
        uint64_t now_ms = host.get_time_sec ? static_cast<uint64_t>(host.get_time_sec() * 1000.0) : 0ULL;
        SettingsTx_Apply(&tx, now_ms, &ph);
        RefreshScreenData(active_screen);
        if (tx_awaiting_confirm) {
            auto dit = docs.find("settings");
            if (dit != docs.end() && dit->second) TriggerModalEntrance(dit->second);
        }
    } else if (act == "tx_confirm") {
        SettingsTx_Confirm(&tx);
        SetBound(status_notice, std::string("Display settings confirmed."), "status_notice");
        RefreshScreenData(active_screen);
    } else if (act == "tx_revert") {
        presets_host_t ph = MakePresetsHost();
        SettingsTx_Revert(&tx, &ph);
        SetBound(status_notice, std::string("Display settings reverted."), "status_notice");
        RefreshScreenData(active_screen);
    } else if (act == "music_prev") {
        if (host.exec_cmd) host.exec_cmd("ogg prev\n");
        SetBound(status_notice, std::string("Switched to previous soundtrack track."), "status_notice");
        RefreshAudioStatus();
    } else if (act == "music_toggle") {
        if (host.exec_cmd) host.exec_cmd("ogg pause\n");
        SetBound(status_notice, std::string("Toggled soundtrack playback."), "status_notice");
        RefreshAudioStatus();
    } else if (act == "music_next") {
        if (host.exec_cmd) host.exec_cmd("ogg next\n");
        SetBound(status_notice, std::string("Switched to next soundtrack track."), "status_notice");
        RefreshAudioStatus();
    } else if (act == "joy_gyro_calibrate") {
        if (host.exec_cmd) host.exec_cmd("joy_gyro_calibrate\n");
        SetBound(status_notice, std::string("Gyro calibration started — hold controller still for 1.5s."), "status_notice");
        RefreshGamepadStatus(false);
    } else if (act == "joy_rumble_test") {
        if (host.exec_cmd) host.exec_cmd("joy_rumble_test\n");
        SetBound(status_notice, std::string("Triggered dual-motor & impulse-trigger haptic test."), "status_notice");
        RefreshGamepadStatus(false);
    } else if (act == "joy_rumble_low") {
        if (host.exec_cmd) host.exec_cmd("joy_rumble_motor low\n");
        SetBound(status_notice, std::string("Testing low-frequency (heavy) motor."), "status_notice");
        RefreshGamepadStatus(false);
    } else if (act == "joy_rumble_high") {
        if (host.exec_cmd) host.exec_cmd("joy_rumble_motor high\n");
        SetBound(status_notice, std::string("Testing high-frequency (crisp) motor."), "status_notice");
        RefreshGamepadStatus(false);
    } else if (act == "joy_rumble_lt") {
        if (host.exec_cmd) host.exec_cmd("joy_rumble_motor lt\n");
        SetBound(status_notice, std::string("Testing left impulse trigger motor."), "status_notice");
        RefreshGamepadStatus(false);
    } else if (act == "joy_rumble_rt") {
        if (host.exec_cmd) host.exec_cmd("joy_rumble_motor rt\n");
        SetBound(status_notice, std::string("Testing right impulse trigger motor."), "status_notice");
        RefreshGamepadStatus(false);
    } else if (act == "joy_bind_defaults") {
        if (host.exec_cmd) host.exec_cmd("joy_bind_defaults\n");
        SetBound(status_notice, std::string("Applied default SDL3 gamepad bindings."), "status_notice");
    } else if (act == "joy_preset_flickstick") {
        if (host.exec_cmd) host.exec_cmd("joy_preset flickstick\n");
        SetBound(status_notice, std::string("Applied Flick Stick + Ratchet Gyro preset."), "status_notice");
        RefreshScreenData(active_screen);
    } else if (act == "joy_preset_modern") {
        if (host.exec_cmd) host.exec_cmd("joy_preset modern\n");
        SetBound(status_notice, std::string("Applied Modern dual-stick preset."), "status_notice");
        RefreshScreenData(active_screen);
    } else if (act == "storage_refresh") {
        RefreshStorageInfo();
        SetBound(status_notice, std::string("Refreshed storage paths and sizes."), "status_notice");
    } else if (act == "storage_clean_caches") {
        std::string msg = "Cache cleaner unavailable.";
        if (host.clean_storage_caches) {
            host.clean_storage_caches(msg);
        } else if (host.exec_cmd) {
            host.exec_cmd("cache_clear\n");
            msg = "Requested regenerable cache clean.";
        }
        RefreshStorageInfo();
        SetBound(status_notice, msg, "status_notice");
    } else if (act == "storage_pick_screenshots") {
        std::string msg = "Folder picker unavailable.";
        if (host.pick_storage_folder) host.pick_storage_folder("fs_screenshotPath", msg);
        else if (host.exec_cmd) { host.exec_cmd("pickScreenshotsFolder\n"); msg = "Choose screenshots folder..."; }
        SetBound(status_notice, msg, "status_notice");
    } else if (act == "storage_pick_videos") {
        std::string msg = "Folder picker unavailable.";
        if (host.pick_storage_folder) host.pick_storage_folder("fs_videoPath", msg);
        else if (host.exec_cmd) { host.exec_cmd("pickVideosFolder\n"); msg = "Choose videos folder..."; }
        SetBound(status_notice, msg, "status_notice");
    } else if (act == "storage_pick_cache") {
        std::string msg = "Folder picker unavailable.";
        if (host.pick_storage_folder) host.pick_storage_folder("fs_cachepath", msg);
        else if (host.exec_cmd) { host.exec_cmd("pickCacheFolder\n"); msg = "Choose cache folder..."; }
        SetBound(status_notice, msg, "status_notice");
    } else if (act == "storage_reset_defaults") {
        SetCvar("fs_screenshotPath", "system");
        SetCvar("fs_videoPath", "system");
        SetCvar("fs_cachepath", "");
        RefreshStorageInfo();
        SetBound(status_notice, std::string("Reset storage paths to system defaults."), "status_notice");
    } else if (act == "toggle_srv_non_empty") {
        SetBound(srv_non_empty, !srv_non_empty, "srv_non_empty");
        servers_list.offset = 0;
        servers_filter_dirty = true;
        RebuildServersWindow();
    } else if (act == "toggle_srv_not_full") {
        SetBound(srv_not_full, !srv_not_full, "srv_not_full");
        servers_list.offset = 0;
        servers_filter_dirty = true;
        RebuildServersWindow();
    } else if (act == "toggle_srv_no_password") {
        SetBound(srv_no_password, !srv_no_password, "srv_no_password");
        servers_list.offset = 0;
        servers_filter_dirty = true;
        RebuildServersWindow();
    } else if (act == "toggle_srv_low_ping") {
        SetBound(srv_low_ping, !srv_low_ping, "srv_low_ping");
        servers_list.offset = 0;
        servers_filter_dirty = true;
        RebuildServersWindow();
    } else if (act == "toggle_srv_compat_only") {
        SetBound(srv_compat_only, !srv_compat_only, "srv_compat_only");
        servers_list.offset = 0;
        servers_filter_dirty = true;
        RebuildServersWindow();
    } else if (act == "connect_selected_server") {
        std::string safe_addr = SanitizeCmdArg(selected_server_addr);
        if (!safe_addr.empty() && host.exec_cmd) {
            std::string cmd = "connect \"" + safe_addr + "\"\n";
            host.exec_cmd(cmd.c_str());
            if (host.on_close_menu) host.on_close_menu();
        }
    } else if (act == "queue_selected_server") {
        std::string safe_addr = SanitizeCmdArg(selected_server_addr);
        if (!safe_addr.empty() && host.exec_cmd) {
            std::string cmd = "connect_queue \"" + safe_addr + "\"\n";
            host.exec_cmd(cmd.c_str());
            SetBound(status_notice, std::string("Queued for ") + safe_addr, "status_notice");
        }
    } else if (act == "refresh_servers") {
        if (host.request_server_refresh) host.request_server_refresh();
        SetBound(status_notice, std::string("Refreshing server list..."), "status_notice");
    } else if (act == "direct_connect") {
        std::string safe_addr = SanitizeCmdArg(direct_connect_addr);
        if (!safe_addr.empty() && host.exec_cmd) {
            std::string cmd = "connect \"" + safe_addr + "\"\n";
            host.exec_cmd(cmd.c_str());
            if (host.on_close_menu) host.on_close_menu();
        }
    } else if (act == "start_server") {
        std::string safe_map = SanitizeCmdArg(host_map);
        std::string safe_host = SanitizeCmdArg(host_hostname.empty() ? "fnTech2 Server" : host_hostname);
        if (host.exec_cmd && !safe_map.empty()) {
            const int gt_count = (ui_spec && ui_spec->gametype_count > 0) ? ui_spec->gametype_count : 1;
            const int rIdx = std::clamp(host_rules, 0, gt_count - 1);
            const char *rk = (ui_spec && ui_spec->gametype_keys[rIdx]) ? ui_spec->gametype_keys[rIdx] : "dm";
            static const char *const kRuleKeys[] = { "open", "standard", "strict" };
            const char *rule_key = kRuleKeys[std::clamp(host_comp_ruleset, 0, 2)];
            std::string common_rules = "set hostname \"" + safe_host +
                "\"; set fraglimit " + std::to_string(host_fraglimit) +
                "; set timelimit " + std::to_string(host_timelimit) +
                "; set dmflags " + std::to_string(host_dmflags) +
                "; set sv_comp_ruleset " + rule_key +
                "; set sv_antilag " + std::to_string(host_antilag ? 1 : 0) + "; ";
            if (cap_bots) {
                const int needed = std::max(host_maxclients, std::max(host_bots + 1, host_bot_autofill));
                std::string cmd = common_rules + "set _ui_nextserver \"" + safe_map +
                    "\"; set _ui_start_rules \"" + rk +
                    "\"; set maxclients " + std::to_string(needed) +
                    "; set bot_startCount " + std::to_string(host_bots) +
                    "; set bot_skill " + std::to_string(host_bot_skill) +
                    "; set bot_minClients " + std::to_string(host_bot_autofill) +
                    "; bot_startmatch\n";
                host.exec_cmd(cmd.c_str());
            } else {
                const int is_coop = EqualsIcase(rk, "coop") ? 1 : 0;
                const int is_dm = is_coop ? 0 : 1;
                std::string cmd = common_rules + "set maxclients " + std::to_string(std::clamp(host_maxclients, 2, 32)) +
                    "; set deathmatch " + std::to_string(is_dm) +
                    "; set coop " + std::to_string(is_coop) +
                    "; map \"" + safe_map + "\"\n";
                host.exec_cmd(cmd.c_str());
            }
            if (cap_online_services && online_can_host_lobby && host_lobby_access > 0 && host.online_create_lobby) {
                const int access_code = host_lobby_access - 1; /* 0=Public, 1=Friends, 2=Private */
                if (host.online_create_lobby(access_code, std::clamp(host_maxclients, 2, 32),
                                             host_lobby_crossplay, safe_host, safe_map, rk)) {
                    SetBound(status_notice, "Published online lobby for " + safe_map + ".", "status_notice");
                    RefreshOnlineState(true);
                }
            }
            if (host.on_close_menu) host.on_close_menu();
        }
    } else if (act == "open_online_hub") {
        if (cap_online_services && online_any_loaded) {
            SetBound(mp_tab, 3, "mp_tab");
            SwitchScreen("multiplayer", true);
        }
    } else if (act == "online_signin") {
        if (cap_online_services && online_service_loaded && host.online_sign_in && host.online_sign_in()) {
            SetBound(status_notice, std::string("Signed in to online services."), "status_notice");
            RefreshOnlineState(true);
        } else {
            SetBound(status_notice, std::string("Online sign-in is currently unavailable."), "status_notice");
        }
    } else if (act == "online_signout") {
        if (cap_online_services && host.online_sign_out) {
            host.online_sign_out();
            SetBound(status_notice, std::string("Signed out of online services."), "status_notice");
            RefreshOnlineState(true);
        }
    } else if (act == "online_refresh") {
        if (cap_online_services) {
            RefreshOnlineState(true);
            SetBound(status_notice, std::string("Refreshed online status."), "status_notice");
        }
    } else if (act == "online_search_lobbies") {
        if (cap_online_services && host.online_search_lobbies &&
            host.online_search_lobbies(online_filter_crossplay, online_filter_not_full, "")) {
            SetBound(status_notice, std::string("Searching crossplay lobbies..."), "status_notice");
            RefreshOnlineState(true);
        } else {
            SetBound(status_notice, std::string("Lobby search unavailable."), "status_notice");
        }
    } else if (act == "online_toggle_crossplay_filter") {
        SetBound(online_filter_crossplay, !online_filter_crossplay, "online_filter_crossplay");
    } else if (act == "online_toggle_not_full_filter") {
        SetBound(online_filter_not_full, !online_filter_not_full, "online_filter_not_full");
    } else if (act == "online_join_code") {
        std::string safe_code = SanitizeCmdArg(online_join_code_input);
        if (cap_online_services && !safe_code.empty() && host.online_join_lobby_code &&
            host.online_join_lobby_code(safe_code)) {
            SetBound(status_notice, "Joining lobby code " + safe_code + "...", "status_notice");
            SetBound(online_join_code_input, std::string(), "online_join_code_input");
            RefreshOnlineState(true);
        } else {
            SetBound(status_notice, std::string("Enter a valid room code to join."), "status_notice");
        }
    } else if (act == "online_quick_create_lobby") {
        if (cap_online_services && host.online_create_lobby) {
            std::string safe_map = SanitizeCmdArg(host_map.empty() ? "dm4" : host_map);
            std::string safe_host = SanitizeCmdArg(host_hostname.empty() ? (profile_title + " Lobby") : host_hostname);
            const int gt_count = (ui_spec && ui_spec->gametype_count > 0) ? ui_spec->gametype_count : 1;
            const int rIdx = std::clamp(host_rules, 0, gt_count - 1);
            const char *rk = (ui_spec && ui_spec->gametype_keys[rIdx]) ? ui_spec->gametype_keys[rIdx] : "dm";
            if (host.online_create_lobby(0, std::clamp(host_maxclients, 2, 32),
                                         host_lobby_crossplay, safe_host, safe_map, rk)) {
                SetBound(status_notice, std::string("Created crossplay lobby."), "status_notice");
                RefreshOnlineState(true);
            } else {
                SetBound(status_notice, std::string("Could not create online lobby."), "status_notice");
            }
        }
    } else if (act == "online_leave_lobby") {
        if (cap_online_services && host.online_leave_lobby && host.online_leave_lobby()) {
            SetBound(status_notice, std::string("Left active lobby."), "status_notice");
            RefreshOnlineState(true);
        }
    } else if (act == "online_copy_room_code") {
        if (!online_room_code.empty() && host.set_clipboard) {
            host.set_clipboard(online_room_code);
            SetBound(status_notice, "Copied room code " + online_room_code + " to clipboard.", "status_notice");
        }
    } else if (act == "online_toggle_voice") {
        if (cap_online_services && host.online_set_voice_tx) {
            bool next_tx = !online_voice_tx;
            if (host.online_set_voice_tx(next_tx)) {
                SetBound(online_voice_tx, next_tx, "online_voice_tx");
                SetBound(online_voice_label, std::string(next_tx ? "Mic: Live" : "Mic: Muted"), "online_voice_label");
                SetBound(status_notice, std::string(next_tx ? "Voice microphone live." : "Voice microphone muted."), "status_notice");
            }
        }
    } else if (act == "online_send_chat") {
        if (cap_online_services && !online_chat_input.empty() && host.online_send_chat) {
            if (host.online_send_chat(online_chat_input, false)) {
                SetBound(status_notice, std::string("Sent lobby chat message."), "status_notice");
                SetBound(online_chat_input, std::string(), "online_chat_input");
            }
        }
    } else if (act == "online_overlay_friends") {
        if (cap_online_services && host.online_open_overlay && host.online_open_overlay("friends", 0ull)) {
            SetBound(status_notice, std::string("Opened platform friends overlay."), "status_notice");
        }
    } else if (act == "online_overlay_achievements") {
        if (cap_online_services && host.online_open_overlay && host.online_open_overlay("achievements", 0ull)) {
            SetBound(status_notice, std::string("Opened platform achievements overlay."), "status_notice");
        }
    } else if (act == "online_overlay_invite") {
        if (cap_online_services && host.online_open_overlay && host.online_open_overlay("lobbyinvite", 0ull)) {
            SetBound(status_notice, std::string("Opened platform invite overlay."), "status_notice");
        }
    } else if (act == "online_query_addons") {
        if (cap_online_services && host.online_query_addons && host.online_query_addons()) {
            SetBound(status_notice, std::string("Queried online add-ons catalog."), "status_notice");
            RefreshOnlineState(true);
        }
    }
}

void RmlRuntime::Impl::ApplyPreset(const std::string &key)
{
    experience_preset_t pid = Presets_FindByKey(key.c_str());
    if (pid == PRESET_INVALID) return;
    presets_host_t ph = MakePresetsHost();
    Presets_ApplyWithHost(pid, &ph);
    SetBound(status_notice, std::string("Applied preset: ") + Presets_GetDesc(pid)->label, "status_notice");
    RefreshScreenData(active_screen);
}

void RmlRuntime::Impl::StepSetting(const std::string &key, int dir)
{
    presets_host_t eff_ph = MakeEffectivePresetsHost();
    for (const auto &def : GetSettingDefs()) {
        if (key != def.key) continue;
        if (!Settings_EvaluateDependencyWithHost(def.dep, &eff_ph, nullptr))
            return;
        if (key == "vid_display") RefreshDisplayList();
        if (key == "al_device" || key == "s_alHrtfId") RefreshAudioStatus();
        if (key == "in_gamepadIndex") RefreshGamepadStatus(true);
        std::string cur = CurrentSettingValue(def);
        auto choices = ChoicesForSetting(def, cur);
        if (choices.empty()) continue;
        int idx = 0;
        bool matched = false;
        for (size_t i = 0; i < choices.size(); ++i) {
            if (EqualsIcase(cur, choices[i].first)) {
                idx = static_cast<int>(i);
                matched = true;
                break;
            }
        }
        if (!matched && !cur.empty()) {
            char *endp = nullptr;
            double v = std::strtod(cur.c_str(), &endp);
            if (endp && *endp == '\0') {
                double best_d = 1e9;
                for (size_t i = 0; i < choices.size(); ++i) {
                    char *cend = nullptr;
                    double cv = std::strtod(choices[i].first.c_str(), &cend);
                    if (cend && *cend == '\0') {
                        double d = std::fabs(v - cv);
                        if (d < best_d) { best_d = d; idx = static_cast<int>(i); }
                    }
                }
            }
        }
        int next = (idx + dir + static_cast<int>(choices.size())) % static_cast<int>(choices.size());
        // The simple Career bars have endpoints. Never jump from mute to full volume.
        if (cap_career && active_screen == "title" &&
            (key == "s_volume" || key == "ogg_volume" || key == "sensitivity"))
            next = std::clamp(idx + dir, 0, static_cast<int>(choices.size()) - 1);
        std::string target_cvar = def.key;
        std::string nval = choices[static_cast<size_t>(next)].first;

        if (key == "vid_fullscreen" && nval == "2") {
            auto modes = ParseExclusiveModeList(GetCvar("vid_modelist", ""));
            if (!modes.empty()) {
                nval = modes[0].first;
            }
        } else if (key == "vid_resolution") {
            int fs_mode = std::atoi(EffectiveCvar("vid_fullscreen", "0").c_str());
            if (fs_mode == 0) {
                target_cvar = "vid_geometry";
                if (std::atoi(EffectiveCvar("r_centerWindow", "0").c_str()) == 0) {
                    nval += ExtractGeometryPosSuffix(EffectiveCvar("vid_geometry", ""));
                }
            } else if (fs_mode >= 2) {
                target_cvar = "vid_fullscreen";
            } else {
                return;
            }
        }

        if (def.display_tx) {
            presets_host_t ph = MakePresetsHost();
            SettingsTx_Stage(&tx, target_cvar.c_str(), nval.c_str(), true, def.snd_restart, &ph);
            SetBound(status_notice, std::string("Staged ") + def.label + " — click Apply Display.", "status_notice");
        } else {
            SetCvar(target_cvar.c_str(), nval.c_str());
            if (def.snd_restart && host.exec_cmd) host.exec_cmd("snd_restart\n");
            SetBound(status_notice, std::string(def.label) + " = " + choices[static_cast<size_t>(next)].second, "status_notice");
        }
        RefreshScreenData(active_screen);
        return;
    }
}

void RmlRuntime::Impl::ResetSetting(const std::string &key)
{
    experience_preset_t pid = Presets_FindByKey(preset_key.c_str());
    if (pid == PRESET_INVALID) pid = PRESET_BALANCED;
    presets_host_t ph = MakePresetsHost();
    if (Presets_ResetRowWithHost(pid, key.c_str(), &ph)) {
        SetBound(status_notice, "Reset " + key + " to preset default.", "status_notice");
        RefreshScreenData(active_screen);
    }
}

void RmlRuntime::Impl::StepPlayer(const std::string &field, int dir)
{
    if (field == "model" && !player_models.empty()) {
        auto it = std::find(player_models.begin(), player_models.end(), player_model);
        int idx = (it != player_models.end()) ? static_cast<int>(it - player_models.begin()) : 0;
        idx = (idx + dir + static_cast<int>(player_models.size())) % static_cast<int>(player_models.size());
        player_model = player_models[static_cast<size_t>(idx)];
        if (host.fetch_player_skins) player_skins = host.fetch_player_skins(player_model);
        player_skin = player_skins.empty() ? "grunt" : player_skins[0];
        SetCvar("skin", (player_model + "/" + player_skin).c_str());
    } else if (field == "skin" && !player_skins.empty()) {
        auto it = std::find(player_skins.begin(), player_skins.end(), player_skin);
        int idx = (it != player_skins.end()) ? static_cast<int>(it - player_skins.begin()) : 0;
        idx = (idx + dir + static_cast<int>(player_skins.size())) % static_cast<int>(player_skins.size());
        player_skin = player_skins[static_cast<size_t>(idx)];
        SetCvar("skin", (player_model + "/" + player_skin).c_str());
    } else if (field == "q1_shirt" || field == "q1_pants") {
        if (field == "q1_shirt") {
            player_q1_shirt = (player_q1_shirt + dir + 14) % 14;
        } else {
            player_q1_pants = (player_q1_pants + dir + 14) % 14;
        }
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%d", player_q1_shirt);
        SetCvar("topcolor", buf);
        std::snprintf(buf, sizeof(buf), "%d", player_q1_pants);
        SetCvar("bottomcolor", buf);
        std::snprintf(buf, sizeof(buf), "%d", (player_q1_shirt << 4) | (player_q1_pants & 15));
        SetCvar("_cl_color", buf);
        if (host.exec_cmd) {
            std::snprintf(buf, sizeof(buf), "color %d %d\n", player_q1_shirt, player_q1_pants);
            host.exec_cmd(buf);
        }
    } else if (field == "h2_class") {
        const int max_cls = (ui_spec && (ui_spec->caps & FNTECH2_UICAP_H2_SIXTH_CLASS)) ? 6 : 5;
        int next = ((player_h2_class_id - 1) + dir + max_cls) % max_cls + 1;
        player_h2_class_id = next;
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%d", next);
        SetCvar("cl_playerclass", buf);
        RefreshSkillLabels();
    } else if (field == "gender") {
        static const char *const kGenders[] = { "male", "female", "none" };
        std::string cur = ToLowerAscii(GetCvar("gender", "male"));
        int idx = 0;
        for (int i = 0; i < 3; ++i) {
            if (cur == kGenders[i]) { idx = i; break; }
        }
        idx = (idx + dir + 3) % 3;
        SetCvar("gender", kGenders[idx]);
    } else if (field == "vwep") {
        bool cur = std::atoi(GetCvar("cl_vwep", "1").c_str()) != 0;
        SetCvar("cl_vwep", cur ? "0" : "1");
    } else if (field == "hand") {
        player_hand = (player_hand + dir + 3) % 3;
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%d", player_hand);
        SetCvar("hand", buf);
    } else if (field == "rail" || field == "rail_spiral") {
        static const char *const kColors[] = { "blue", "cyan", "green", "yellow", "red", "magenta", "white" };
        int n = static_cast<int>(sizeof(kColors) / sizeof(kColors[0]));
        const bool is_spiral = (field == "rail_spiral");
        const std::string &cur = is_spiral ? player_rail_spiral_color : player_rail_color;
        int idx = 0;
        for (int i = 0; i < n; ++i) {
            if (ToLowerAscii(cur) == kColors[i]) { idx = i; break; }
        }
        idx = (idx + dir + n) % n;
        SetCvar(is_spiral ? "cl_railspiral_color" : "cl_railcore_color", kColors[idx]);
    }
    RefreshScreenData(active_screen.empty() ? "player" : active_screen);
}

/* =========================================================================
 * Visual HUD Designer Controller (hud_editor screen)
 * ========================================================================= */

static constexpr const char *kHudEditorSnapshotCvars[] = {
    "ui_hud_mode", "ui_hud_layout", "ui_hud_font", "ui_hud_bg", "ui_hud_accent",
    "ui_hud_bar_style", "ui_hud_scale", "ui_hud_bars", "ui_hud_show_map",
    "ui_hud_custom", "cl_weapon_bar", "ui_chat_mode", "ui_chat_pos",
    "ui_chat_notify", "ui_chat_width", "ui_chat_timestamps", "ui_chat_lines",
    "scr_safe_zone", "scr_alpha"
};

void RmlRuntime::Impl::InitHudEditorSlots(Rml::ElementDocument *doc)
{
    hud_editor.doc = doc;
    if (!doc) return;
    hud_editor.canvas = doc->GetElementById("he-canvas");
    hud_editor.canvas_grid = doc->GetElementById("he-grid");
    hud_editor.canvas_safe_box = doc->GetElementById("he-safe-box");
    hud_editor.canvas_wbar_bottom = doc->GetElementById("he-wbar-bottom");
    hud_editor.canvas_wbar_right = doc->GetElementById("he-wbar-right");
    hud_editor.canvas_wbar_q3 = doc->GetElementById("he-wbar-q3");

    static const char *const kZoneSuffix[static_cast<size_t>(HudZone::Count)] = {
        "tl", "tc", "tr", "ml", "mr", "bl", "bc", "br"
    };
    for (size_t i = 0; i < static_cast<size_t>(HudZone::Count); ++i) {
        hud_editor.canvas_zones[i] = doc->GetElementById(std::string("he-zone-") + kZoneSuffix[i]);
        hud_editor.canvas_pads[i]  = doc->GetElementById(std::string("he-zpad-") + kZoneSuffix[i]);
        hud_editor.zone_btns[i]    = doc->GetElementById("he-zbtn-" + std::to_string(i));
    }
    for (size_t i = 0; i < static_cast<size_t>(HudWidgetId::Count); ++i) {
        HudWidgetId wid = static_cast<HudWidgetId>(i);
        hud_editor.canvas_widgets[i]   = doc->GetElementById(std::string("he-w-") + HudWidgetKey(wid));
        hud_editor.widget_list_btns[i] = doc->GetElementById("he-wbtn-" + std::to_string(i));
    }
    for (int i = 0; i < 6; ++i)
        hud_editor.preset_btns[i] = doc->GetElementById("he-pre-" + std::to_string(i));
    for (int i = 0; i < 4; ++i)
        hud_editor.scen_btns[i] = doc->GetElementById("he-scen-" + std::to_string(i));
}

void RmlRuntime::Impl::OpenHudEditorSession()
{
    hud_editor.orig_cvars.clear();
    for (const char *name : kHudEditorSnapshotCvars)
        hud_editor.orig_cvars.emplace_back(name, GetCvar(name));

    const std::string pkey = host.get_profile_key ? ToLowerAscii(host.get_profile_key()) : "q2";
    hud_editor.draft_plan = BuildDefaultHudPlan(
        GetCvar("ui_hud_layout", "auto"),
        GetCvar("ui_hud_mode", "modern"),
        pkey,
        GetCvar("ui_chat_pos", "auto"));
    ApplyHudCustomString(hud_editor.draft_plan, GetCvar("ui_hud_custom", ""));
    hud_editor.orig_plan = hud_editor.draft_plan;
    hud_editor.selected = HudWidgetId::Vitals;
    hud_editor.active = true;
    SetBound(he_status_lbl, std::string("Click any widget to select, then click a highlighted zone to snap cleanly."), "he_status_lbl");
}

void RmlRuntime::Impl::SyncHudEditorView()
{
    auto &he = hud_editor;
    const std::string pkey = host.get_profile_key ? ToLowerAscii(host.get_profile_key()) : "q2";
    const std::string mode = ToLowerAscii(GetCvar("ui_hud_mode", "modern"));
    const std::string font = ToLowerAscii(GetCvar("ui_hud_font", "modern"));
    const std::string bg   = ToLowerAscii(GetCvar("ui_hud_bg", "themed"));
    const std::string acc  = ToLowerAscii(GetCvar("ui_hud_accent", "auto"));
    const std::string bars = ToLowerAscii(GetCvar("ui_hud_bar_style", "auto"));
    const bool bars_on     = std::atoi(GetCvar("ui_hud_bars", "1").c_str()) != 0 && bars != "off";
    const int wbar_mode    = std::clamp(std::atoi(GetCvar("cl_weapon_bar", "1").c_str()), 0, 3);
    const int chat_mode    = std::clamp(std::atoi(GetCvar("ui_chat_mode", "1").c_str()), 0, 2);
    const int chat_notify  = std::clamp(std::atoi(GetCvar("ui_chat_notify", "1").c_str()), 0, 2);
    const std::string chat_w = ToLowerAscii(GetCvar("ui_chat_width", "standard"));
    const bool chat_ts     = std::atoi(GetCvar("ui_chat_timestamps", "1").c_str()) != 0;
    const int chat_lines   = std::clamp(std::atoi(GetCvar("ui_chat_lines", "6").c_str()), 3, 12);
    const float g_scale    = static_cast<float>(std::atof(GetCvar("ui_hud_scale", "1.0").c_str()));
    const float safe_f     = std::clamp(static_cast<float>(std::atof(GetCvar("scr_safe_zone", "0.02").c_str())), 0.0f, 0.12f);
    const float alpha_f    = std::clamp(static_cast<float>(std::atof(GetCvar("scr_alpha", "1.0").c_str())), 0.25f, 1.0f);

    /* Update selected widget inspector labels */
    const auto &sel = he.draft_plan.At(he.selected);
    SetBound(he_sel_name, std::string(HudWidgetLabel(he.selected)), "he_sel_name");
    SetBound(he_sel_desc, std::string(HudWidgetDesc(he.selected)), "he_sel_desc");
    SetBound(he_sel_zone, std::string(HudZoneLabel(sel.zone)), "he_sel_zone");
    SetBound(he_sel_vis,  std::string(sel.visible ? "Visible" : "Hidden"), "he_sel_vis");
    SetBound(he_sel_scale, std::to_string(sel.scale_pct) + "%", "he_sel_scale");
    SetBound(he_grid_lbl, std::string(he.show_grid ? "On" : "Off"), "he_grid_lbl");

    /* Update global style stepper labels */
    SetBound(he_hud_mode_lbl,
             mode == "classic" ? std::string("Classic") :
             (mode == "minimal" ? std::string("Minimal") :
             (mode == "competitive" ? std::string("Competitive") : std::string("Modern"))),
             "he_hud_mode_lbl");
    SetBound(he_hud_font_lbl,
             font == "modern_mono" ? std::string("Modern Mono") :
             (font == "classic" ? std::string("Classic Font") :
             (font == "retro_pixel" ? std::string("8x8 Pixel") : std::string("Modern Sans"))),
             "he_hud_font_lbl");
    SetBound(he_hud_bg_lbl,
             bg == "glass" ? std::string("Frosted Glass") :
             (bg == "minimal" ? std::string("Borderless") :
             (bg == "solid" ? std::string("Solid Dark") : std::string("Game Themed"))),
             "he_hud_bg_lbl");
    auto cap_first = [](const std::string &s) -> std::string {
        if (s.empty() || s == "auto") return "Game Theme";
        std::string r = s;
        if (r[0] >= 'a' && r[0] <= 'z') r[0] = static_cast<char>(r[0] - ('a' - 'A'));
        return r;
    };
    SetBound(he_hud_accent_lbl, cap_first(acc), "he_hud_accent_lbl");
    SetBound(he_hud_bars_lbl,
             !bars_on ? std::string("Off") :
             (bars == "thick" ? std::string("Thick Fill") :
             (bars == "segmented" ? std::string("Segmented") : std::string("Slim Line"))),
             "he_hud_bars_lbl");
    static const char *const kWbLabels[4] = { "Hidden", "Quake 3 Style", "Bottom Static", "Right Side" };
    SetBound(he_wbar_lbl, std::string(kWbLabels[wbar_mode]), "he_wbar_lbl");
    static const char *const kCmLabels[3] = { "Classic", "Retained", "Hidden" };
    SetBound(he_chat_mode_lbl, std::string(kCmLabels[chat_mode]), "he_chat_mode_lbl");
    static const char *const kCnLabels[3] = { "Chat Only", "Chat + Notices", "All Console" };
    SetBound(he_chat_notify_lbl, std::string(kCnLabels[chat_notify]), "he_chat_notify_lbl");
    SetBound(he_chat_lines_lbl, std::to_string(chat_lines) + " Lines", "he_chat_lines_lbl");
    SetBound(he_chat_width_lbl,
             chat_w == "compact" ? std::string("Compact") : (chat_w == "wide" ? std::string("Wide") : std::string("Standard")),
             "he_chat_width_lbl");
    SetBound(he_chat_ts_lbl, std::string(chat_ts ? "On" : "Off"), "he_chat_ts_lbl");
    char tmp[32];
    std::snprintf(tmp, sizeof(tmp), "%d%%", static_cast<int>(std::lround((g_scale > 0.1f ? g_scale : 1.0f) * 100.0f)));
    SetBound(he_hud_scale_lbl, std::string(tmp), "he_hud_scale_lbl");
    std::snprintf(tmp, sizeof(tmp), "Safe %d%%", static_cast<int>(std::lround(safe_f * 100.0f)));
    SetBound(he_hud_safe_lbl, std::string(tmp), "he_hud_safe_lbl");
    std::snprintf(tmp, sizeof(tmp), "%d%%", static_cast<int>(std::lround(alpha_f * 100.0f)));
    SetBound(he_hud_alpha_lbl, std::string(tmp), "he_hud_alpha_lbl");

    if (!he.doc || !he.canvas) {
        dirty_layout = true;
        return;
    }

    /* Apply active visual family, font, backing, accent & bar style to live preview canvas */
    std::string fam_cls = "hud-family-industrial";
    if (pkey == "gravitybone" || pkey == "tfol")                fam_cls = "hud-family-blendo";
    else if (active_theme.family == FNTECH2_UI_FAMILY_GOTHIC)   fam_cls = "hud-family-gothic";
    else if (active_theme.family == FNTECH2_UI_FAMILY_NOIR_CYBER) fam_cls = "hud-family-noir";
    else if (active_theme.family == FNTECH2_UI_FAMILY_TACTICAL) fam_cls = "hud-family-tactical";
    else if (active_theme.family == FNTECH2_UI_FAMILY_ARCADE_INDIE) fam_cls = "hud-family-arcade";

    std::string fnt_cls = font == "modern_mono" ? "hud-font-mono"
                        : (font == "classic" ? "hud-font-classic"
                        : (font == "retro_pixel" ? "hud-font-pixel" : "hud-font-modern"));
    std::string bg_cls  = bg == "glass" ? "hud-bg-glass"
                        : (bg == "minimal" ? "hud-bg-minimal"
                        : (bg == "solid" ? "hud-bg-solid" : "hud-bg-themed"));
    std::string acc_cls = (acc == "amber" || acc == "cyan" || acc == "emerald" ||
                           acc == "crimson" || acc == "gold" || acc == "violet" || acc == "ice")
                          ? ("hud-accent-" + acc) : "hud-accent-auto";
    std::string bar_cls = !bars_on ? "hud-bars-off"
                        : (bars == "thick" ? "hud-bars-thick"
                        : (bars == "segmented" ? "hud-bars-segmented" : "hud-bars-slim"));

    he.canvas->SetAttribute("class",
        "he-canvas hud-root " + fam_cls + " " + fnt_cls + " " + bg_cls + " " + acc_cls + " " + bar_cls);

    if (he.canvas_grid) he.canvas_grid->SetClass("hidden", !he.show_grid);
    if (he.canvas_safe_box) {
        he.canvas_safe_box->SetClass("hidden", !he.show_safe_frame);
        std::snprintf(tmp, sizeof(tmp), "%.1f%%", safe_f * 100.0f);
        he.canvas_safe_box->SetProperty("top", tmp);
        he.canvas_safe_box->SetProperty("bottom", tmp);
        he.canvas_safe_box->SetProperty("left", tmp);
        he.canvas_safe_box->SetProperty("right", tmp);
    }

    /* Reparent preview widgets cleanly into their snapped aligned zones */
    auto reparent = [](Rml::Element *child, Rml::Element *target) {
        if (!child || !target || child->GetParentNode() == target) return;
        Rml::Element *p = child->GetParentNode();
        if (!p) return;
        if (Rml::ElementPtr moved = p->RemoveChild(child))
            target->AppendChild(std::move(moved));
    };

    static constexpr HudWidgetId kOrder[] = {
        HudWidgetId::Map, HudWidgetId::Banner, HudWidgetId::Telemetry,
        HudWidgetId::Subtitles, HudWidgetId::Chat, HudWidgetId::Extras,
        HudWidgetId::Vitals, HudWidgetId::Ammo
    };
    for (int zi = 0; zi < static_cast<int>(HudZone::Count); ++zi) {
        HudZone z = static_cast<HudZone>(zi);
        Rml::Element *zbox = he.canvas_zones[zi];
        if (!zbox) continue;
        for (HudWidgetId wid : kOrder) {
            if (he.draft_plan.At(wid).zone == z) {
                reparent(he.canvas_widgets[static_cast<size_t>(wid)], zbox);
            }
        }
    }

    /* Highlight valid target zones & active zone on both canvas and inspector 3x3 snap grid */
    for (int zi = 0; zi < static_cast<int>(HudZone::Count); ++zi) {
        HudZone z = static_cast<HudZone>(zi);
        const bool ok = HudWidgetAllowsZone(he.selected, z);
        const bool is_cur = (sel.zone == z);
        if (he.canvas_pads[zi]) {
            he.canvas_pads[zi]->SetClass("valid-target", ok && !is_cur);
            he.canvas_pads[zi]->SetClass("active-zone", is_cur);
        }
        if (he.zone_btns[zi]) {
            he.zone_btns[zi]->SetClass("active", is_cur);
            he.zone_btns[zi]->SetClass("disabled", !ok);
        }
    }

    /* Highlight selected widget & hidden visual cues */
    for (int wi = 0; wi < static_cast<int>(HudWidgetId::Count); ++wi) {
        HudWidgetId wid = static_cast<HudWidgetId>(wi);
        const auto &wp = he.draft_plan.At(wid);
        const bool is_sel = (wid == he.selected);
        if (he.canvas_widgets[wi]) {
            he.canvas_widgets[wi]->SetClass("selected", is_sel);
            he.canvas_widgets[wi]->SetClass("is-hidden-widget", !wp.visible);
            he.canvas_widgets[wi]->SetClass("hud-wscale-80",  wp.scale_pct == 80);
            he.canvas_widgets[wi]->SetClass("hud-wscale-90",  wp.scale_pct == 90);
            he.canvas_widgets[wi]->SetClass("hud-wscale-110", wp.scale_pct == 110);
            he.canvas_widgets[wi]->SetClass("hud-wscale-125", wp.scale_pct == 125);
        }
        if (he.widget_list_btns[wi]) {
            he.widget_list_btns[wi]->SetClass("active", is_sel);
            he.widget_list_btns[wi]->SetClass("off-flag", !wp.visible);
        }
    }

    /* Weapon bar preview (0=hidden, 1=Quake 3, 2=Bottom static, 3=Right side) */
    if (he.canvas_wbar_q3)     he.canvas_wbar_q3->SetClass("hidden", wbar_mode != 1);
    if (he.canvas_wbar_bottom) he.canvas_wbar_bottom->SetClass("hidden", wbar_mode != 2);
    if (he.canvas_wbar_right)  he.canvas_wbar_right->SetClass("hidden", wbar_mode != 3);

    /* Preview scenario tuning (Normal, Combat Low-HP, Chat & Scroll, All Overlays) */
    const int sc = he.preview_scenario;
    for (int i = 0; i < 4; ++i) {
        if (he.scen_btns[i]) he.scen_btns[i]->SetClass("active", i == sc);
    }
    if (Rml::Element *hp_card = he.doc->GetElementById("he-p-hp-card")) {
        hp_card->SetClass("hud-tone-health", sc != 1);
        hp_card->SetClass("hud-tone-health-low", sc == 1);
    }
    if (Rml::Element *hp_val = he.doc->GetElementById("he-p-hp-val")) {
        hp_val->SetInnerRML(sc == 1 ? "18" : "100");
    }
    if (Rml::Element *hp_fill = he.doc->GetElementById("he-p-hp-fill")) {
        hp_fill->SetProperty("width", sc == 1 ? "18%" : "100%");
    }
    if (Rml::Element *chat_in = he.doc->GetElementById("he-chat-p-in")) {
        chat_in->SetClass("hidden", sc != 2 && sc != 3);
    }
    if (Rml::Element *chat_hd = he.doc->GetElementById("he-chat-p-head")) {
        chat_hd->SetClass("hidden", sc != 2 && sc != 3);
    }
    if (he.canvas_widgets[static_cast<size_t>(HudWidgetId::Centerprint)]) {
        bool show_cp = (sc == 3) || (he.selected == HudWidgetId::Centerprint);
        he.canvas_widgets[static_cast<size_t>(HudWidgetId::Centerprint)]->SetClass("hidden", !show_cp);
    }
    if (he.canvas_widgets[static_cast<size_t>(HudWidgetId::Banner)]) {
        bool show_bn = (sc == 1 || sc == 3) || (he.selected == HudWidgetId::Banner);
        he.canvas_widgets[static_cast<size_t>(HudWidgetId::Banner)]->SetClass("hidden", !show_bn);
    }
    if (he.canvas_widgets[static_cast<size_t>(HudWidgetId::Subtitles)]) {
        bool show_sb = (sc == 3) || (he.selected == HudWidgetId::Subtitles);
        he.canvas_widgets[static_cast<size_t>(HudWidgetId::Subtitles)]->SetClass("hidden", !show_sb);
    }

    const auto &presets = GetHudDesignerPresets();
    for (size_t i = 0; i < presets.size() && i < 6; ++i) {
        if (he.preset_btns[i])
            he.preset_btns[i]->SetClass("active", he.active_preset_id == presets[i].id);
    }

    dirty_layout = true;
}

void RmlRuntime::Impl::HudEditorSelectWidget(HudWidgetId id)
{
    hud_editor.selected = id;
    if (ui_spec) PlayMenuSound(ui_spec->menu_sound_move);
    SetBound(he_status_lbl,
             std::string("Selected ") + HudWidgetLabel(id) + " — click any highlighted zone to snap.",
             "he_status_lbl");
    SyncHudEditorView();
}

void RmlRuntime::Impl::HudEditorMoveSelectedToZone(HudZone z)
{
    if (!HudWidgetAllowsZone(hud_editor.selected, z)) {
        SetBound(he_status_lbl,
                 std::string(HudWidgetLabel(hud_editor.selected)) + " cannot anchor to " + HudZoneLabel(z) + ".",
                 "he_status_lbl");
        return;
    }
    hud_editor.draft_plan.At(hud_editor.selected).zone = z;
    hud_editor.active_preset_id.clear();
    if (hud_editor.selected == HudWidgetId::Chat) {
        SetCvar("ui_chat_pos", HudZoneKey(z));
    }
    HudEditorCommitDraft();
    if (ui_spec) PlayMenuSound(ui_spec->menu_sound_select);
    SetBound(he_status_lbl,
             std::string("Snapped ") + HudWidgetLabel(hud_editor.selected) + " to " + HudZoneLabel(z) + ".",
             "he_status_lbl");
    SyncHudEditorView();
}

void RmlRuntime::Impl::HudEditorToggleSelectedVis()
{
    auto &wp = hud_editor.draft_plan.At(hud_editor.selected);
    wp.visible = !wp.visible;
    hud_editor.active_preset_id.clear();
    HudEditorCommitDraft();
    if (ui_spec) PlayMenuSound(ui_spec->menu_sound_move);
    SetBound(he_status_lbl,
             std::string(HudWidgetLabel(hud_editor.selected)) + (wp.visible ? " shown." : " hidden."),
             "he_status_lbl");
    SyncHudEditorView();
}

void RmlRuntime::Impl::HudEditorStepSelectedScale(int dir)
{
    static constexpr int kScales[5] = { 80, 90, 100, 110, 125 };
    auto &wp = hud_editor.draft_plan.At(hud_editor.selected);
    int idx = 2;
    for (int i = 0; i < 5; ++i) {
        if (wp.scale_pct == kScales[i]) { idx = i; break; }
    }
    idx = std::clamp(idx + (dir >= 0 ? 1 : -1), 0, 4);
    wp.scale_pct = kScales[idx];
    hud_editor.active_preset_id.clear();
    HudEditorCommitDraft();
    if (ui_spec) PlayMenuSound(ui_spec->menu_sound_move);
    SyncHudEditorView();
}

void RmlRuntime::Impl::HudEditorApplyPreset(const std::string &preset_id)
{
    const HudDesignerPresetDef *p = FindHudDesignerPreset(preset_id);
    if (!p) return;
    SetCvar("ui_hud_mode", p->hud_mode);
    SetCvar("ui_hud_layout", p->hud_layout);
    SetCvar("ui_hud_font", p->hud_font);
    SetCvar("ui_hud_bg", p->hud_bg);
    SetCvar("ui_hud_accent", p->hud_accent);
    SetCvar("ui_hud_bar_style", p->bar_style);
    SetCvar("ui_hud_bars", std::string(p->bar_style) == "off" ? "0" : "1");
    SetCvar("cl_weapon_bar", p->weapon_bar);
    SetCvar("ui_chat_pos", p->chat_pos);
    SetCvar("ui_hud_show_map", p->show_map);
    SetCvar("ui_hud_custom", p->custom);

    const std::string pkey = host.get_profile_key ? ToLowerAscii(host.get_profile_key()) : "q2";
    hud_editor.draft_plan = BuildDefaultHudPlan(p->hud_layout, p->hud_mode, pkey, p->chat_pos);
    ApplyHudCustomString(hud_editor.draft_plan, p->custom);
    hud_editor.active_preset_id = p->id;
    hud_pref_poll_frames = 16;
    if (ui_spec) PlayMenuSound(ui_spec->menu_sound_select);
    SetBound(he_status_lbl, std::string("Applied preset: ") + p->name + " — " + p->summary, "he_status_lbl");
    SyncHudEditorView();
}

void RmlRuntime::Impl::HudEditorCommitDraft()
{
    const std::string pkey = host.get_profile_key ? ToLowerAscii(host.get_profile_key()) : "q2";
    HudLayoutPlan base = BuildDefaultHudPlan(
        GetCvar("ui_hud_layout", "auto"),
        GetCvar("ui_hud_mode", "modern"),
        pkey,
        GetCvar("ui_chat_pos", "auto"));
    std::string diff = SerializeHudCustomDiff(hud_editor.draft_plan, base);
    SetCvar("ui_hud_custom", diff.c_str());
    hud_pref_poll_frames = 16;
}

void RmlRuntime::Impl::HudEditorRevertDraft()
{
    for (const auto &[name, value] : hud_editor.orig_cvars) {
        if (GetCvar(name) != value)
            SetCvar(name, value.c_str());
    }
    hud_editor.draft_plan = hud_editor.orig_plan;
    hud_editor.active_preset_id.clear();
    hud_pref_poll_frames = 16;
    if (ui_spec) PlayMenuSound(ui_spec->menu_sound_back);
    SetBound(he_status_lbl, std::string("Reverted all HUD changes from this session."), "he_status_lbl");
    SyncHudEditorView();
}

void RmlRuntime::Impl::HudEditorResetAll()
{
    HudEditorApplyPreset("default");
    SetCvar("ui_hud_scale", "1.0");
    SetCvar("scr_safe_zone", "0.02");
    SetCvar("scr_alpha", "1.0");
    SetCvar("ui_chat_mode", "1");
    SetCvar("ui_chat_lines", "6");
    SetCvar("ui_chat_width", "standard");
    SetCvar("ui_chat_timestamps", "1");
    SetCvar("ui_chat_notify", "1");
    SetBound(he_status_lbl, std::string("Reset HUD layout, styling, weapon bar, and chat to game defaults."), "he_status_lbl");
    SyncHudEditorView();
}

void RmlRuntime::Impl::HudEditorStepGlobal(const std::string &prop, int dir)
{
    auto cycle = [&](const char *cvar, const char *def, const std::vector<const char *> &vals) {
        std::string cur = ToLowerAscii(GetCvar(cvar, def));
        int idx = 0;
        for (size_t i = 0; i < vals.size(); ++i) {
            if (cur == vals[i]) { idx = static_cast<int>(i); break; }
        }
        int n = static_cast<int>(vals.size());
        idx = (idx + (dir >= 0 ? 1 : -1) + n) % n;
        SetCvar(cvar, vals[static_cast<size_t>(idx)]);
    };

    if (prop == "mode") {
        cycle("ui_hud_mode", "modern", { "modern", "minimal", "competitive", "classic" });
        // Competitive mode centers unmodified widgets. Keep explicit overrides.
        hud_editor.draft_plan = BuildDefaultHudPlan(GetCvar("ui_hud_layout", "auto"),
            GetCvar("ui_hud_mode", "modern"), profile_key, GetCvar("ui_chat_pos", "auto"));
        ApplyHudCustomString(hud_editor.draft_plan, GetCvar("ui_hud_custom"));
    } else if (prop == "font") cycle("ui_hud_font", "modern", { "modern", "modern_mono", "classic", "retro_pixel" });
    else if (prop == "bg")     cycle("ui_hud_bg", "themed", { "themed", "glass", "minimal", "solid" });
    else if (prop == "accent") cycle("ui_hud_accent", "auto", { "auto", "amber", "cyan", "emerald", "crimson", "gold", "violet", "ice" });
    else if (prop == "bars") {
        cycle("ui_hud_bar_style", "slim", { "slim", "thick", "segmented", "off" });
        SetCvar("ui_hud_bars", ToLowerAscii(GetCvar("ui_hud_bar_style", "slim")) == "off" ? "0" : "1");
    } else if (prop == "wbar")        cycle("cl_weapon_bar", "1", { "0", "1", "2", "3" });
    else if (prop == "chat_mode")     cycle("ui_chat_mode", "1", { "1", "0", "2" });
    else if (prop == "chat_notify")   cycle("ui_chat_notify", "1", { "0", "1", "2" });
    else if (prop == "chat_width")    cycle("ui_chat_width", "standard", { "compact", "standard", "wide" });
    else if (prop == "chat_ts")       cycle("ui_chat_timestamps", "1", { "1", "0" });
    else if (prop == "scale")         cycle("ui_hud_scale", "1.0", { "0.75", "0.85", "1.0", "1.15", "1.25", "1.5" });
    else if (prop == "safe")          cycle("scr_safe_zone", "0.02", { "0.0", "0.02", "0.04", "0.06", "0.08", "0.10" });
    else if (prop == "alpha")         cycle("scr_alpha", "1.0", { "0.5", "0.7", "0.85", "1.0" });

    hud_editor.active_preset_id.clear();
    hud_pref_poll_frames = 16;
    if (ui_spec) PlayMenuSound(ui_spec->menu_sound_move);
    SyncHudEditorView();
}

} // namespace fntech2::ui
