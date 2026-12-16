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

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fntech2::ui {

namespace {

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

const char *ShortChipLabelForPreset(const preset_desc_t *desc)
{
    if (!desc) return "";
    switch (desc->id) {
    case PRESET_VERITE:   return "Verite";
    case PRESET_MYSTIQUE: return "Mystique";
    case PRESET_POWERVR:  return "PowerVR";
    case PRESET_PSX:      return "PSX";
    case PRESET_N64:      return "N64";
    case PRESET_BALANCED: return "Balanced";
    case PRESET_ULTRA:    return "Ultra";
    default:              return desc->label ? desc->label : desc->key;
    }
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
            if (ToLowerAscii(dev) == ToLowerAscii(cur))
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
            if (ToLowerAscii(prof) == ToLowerAscii(cur))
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
    shell_slots.clear();
    for (int i = 0; i < PRESET_COUNT; ++i) {
        title_preset_chips[i] = nullptr;
        settings_preset_cards[i] = nullptr;
    }
    active_preset_dom_idx = -1;

    for (size_t g = 0; g < kSettingsTabGroups; ++g) {
        for (auto &s : tab_setting_slots[g]) s = SettingSlotDom{};
        settings_pagers[g] = nullptr;
        settings_pager_lbls[g] = nullptr;
        settings_pager_cache[g].clear();
        settings_pager_vis[g] = false;
        tab_populated[g] = false;
        tab_slots_inited[g] = false;
        tab_offsets[g] = 0;
    }
    for (auto &b : settings_tab_btns) b = nullptr;
    for (auto &p : settings_panes) p = nullptr;
    active_settings_pane = -1;
    active_settings_btn = -1;
    for (auto &s : storage_slots) s = StorageSlotDom{};
    for (auto &s : map_slots) s = MapSlotDom{};
    for (auto &s : server_slots) s = ServerSlotDom{};
    for (auto &s : demo_slots) s = DemoSlotDom{};
    for (auto &s : save_slots) s = SaveSlotDom{};
    for (auto &s : mod_slots) s = ModSlotDom{};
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

void RmlRuntime::Impl::InitPresetChips(Rml::ElementDocument *doc)
{
    if (!doc) return;
    Rml::Element *host_el = doc->GetElementById("title-preset-chips");
    if (!host_el) return;

    std::string html;
    html.reserve(PRESET_COUNT * 128);
    for (int i = 0; i < PRESET_COUNT; ++i) {
        const preset_desc_t *desc = Presets_GetDesc(static_cast<experience_preset_t>(i));
        if (!desc || !desc->key) continue;
        html += "<div id=\"tpc_" + std::to_string(i) + "\" class=\"chip\" data-event-click=\"apply_preset('" +
                std::string(desc->key) + "')\">" + EscapeRmlText(ShortChipLabelForPreset(desc)) + "</div>";
    }
    host_el->SetInnerRML(html);
    for (int i = 0; i < PRESET_COUNT; ++i) {
        title_preset_chips[i] = doc->GetElementById("tpc_" + std::to_string(i));
    }
    active_preset_dom_idx = -1;
    SyncActivePresetVisuals();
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
        settings_preset_cards[i] = doc->GetElementById("spc_" + std::to_string(i));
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
        if (title_preset_chips[i])
            title_preset_chips[i]->SetClass("active", is_act);
        if (settings_preset_cards[i])
            settings_preset_cards[i]->SetClass("active", is_act);
    }
    active_preset_dom_idx = target;
}

void RmlRuntime::Impl::InitSettingSlotGroup(Rml::ElementDocument *doc, size_t group,
                                            const char *host_id, const char *pager_id,
                                            const char *pager_lbl_id)
{
    settings_pagers[group] = doc->GetElementById(pager_id);
    settings_pager_lbls[group] = VirtualListSlot::EnsureTextChild(doc->GetElementById(pager_lbl_id));
    settings_pager_vis[group] = false;
    settings_pager_cache[group].clear();

    Rml::Element *host_el = doc->GetElementById(host_id);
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
        std::string p = "sg" + std::to_string(group) + "_" + std::to_string(i);
        s.row = doc->GetElementById(p);
        s.label = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_l"));
        s.desc = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_d"));
        s.reset = doc->GetElementById(p + "_r");
        s.prev = doc->GetElementById(p + "_p");
        s.val = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_v"));
        s.next = doc->GetElementById(p + "_n");
        s.visible = false;
        s.modified = false;
        s.disabled = false;
    }
    tab_slots_inited[group] = true;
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

void RmlRuntime::Impl::SyncSettingsTabVisibility(bool force_all)
{
    int target_pane = !settings_filter.empty() ? 8 : std::clamp(settings_tab, 0, 7);
    int target_btn = settings_filter.empty() ? std::clamp(settings_tab, 0, 7) : -1;
    if (!force_all && target_pane == active_settings_pane && target_btn == active_settings_btn) {
        return;
    }
    if (force_all) {
        for (int i = 0; i < 8; ++i) {
            if (settings_tab_btns[i]) {
                settings_tab_btns[i]->SetClass("active", i == target_btn);
            }
        }
        for (int i = 0; i < 9; ++i) {
            if (settings_panes[i]) {
                const bool vis = (i == target_pane);
                settings_panes[i]->SetClass("tab-inactive", false);
                settings_panes[i]->SetProperty("visibility", vis ? "visible" : "hidden");
            }
        }
    } else {
        if (active_settings_btn >= 0 && active_settings_btn < 8 && settings_tab_btns[active_settings_btn])
            settings_tab_btns[active_settings_btn]->SetClass("active", false);
        if (target_btn >= 0 && target_btn < 8 && settings_tab_btns[target_btn])
            settings_tab_btns[target_btn]->SetClass("active", true);
        if (active_settings_pane >= 0 && active_settings_pane < 9 && settings_panes[active_settings_pane])
            settings_panes[active_settings_pane]->SetProperty("visibility", "hidden");
        if (target_pane >= 0 && target_pane < 9 && settings_panes[target_pane])
            settings_panes[target_pane]->SetProperty("visibility", "visible");
    }
    active_settings_pane = target_pane;
    active_settings_btn = target_btn;
}

void RmlRuntime::Impl::InitDocumentSlots(const std::string &screen, Rml::ElementDocument *doc)
{
    if (!doc) return;
    if (screen == "title") {
        InitPresetChips(doc);
    } else if (screen == "settings") {
        InitPresetCards(doc);
        for (int i = 0; i < 8; ++i) {
            settings_tab_btns[i] = doc->GetElementById("tab-btn-" + std::to_string(i));
            settings_panes[i] = doc->GetElementById("pane-tab-" + std::to_string(i));
        }
        settings_panes[8] = doc->GetElementById("pane-search");
        /* Settings tab slot groups (0..6) are created lazily on first tab visit or idle
         * warm-up so cold-opening Settings (Tab 0: Presets) stays well under 5 ms. */
        SyncSettingsTabVisibility(true);
        if (Rml::Element *host_el = doc->GetElementById("storage-slot-host")) {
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
                std::string p = "st_" + std::to_string(i);
                s.row = doc->GetElementById(p);
                s.label = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_l"));
                s.path = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_p"));
                s.size = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_s"));
                s.visible = false;
            }
        }
    } else if (screen == "campaigns") {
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
                char buf[384];
                std::snprintf(buf, sizeof(buf),
                    "<div id=\"svr_%zu\" class=\"table-row hidden\" data-event-click=\"connect_server_slot(%zu)\">"
                    "<div id=\"svr_%zu_n\" class=\"col-grow\"></div>"
                    "<div id=\"svr_%zu_m\" class=\"col-md\"></div>"
                    "<div id=\"svr_%zu_p\" class=\"col-sm\"></div>"
                    "<div id=\"svr_%zu_g\" class=\"col-sm\"></div></div>",
                    i, i, i, i, i, i);
                html += buf;
            }
            host_el->SetInnerRML(html);
            for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                auto &s = server_slots[i];
                s = ServerSlotDom{};
                std::string p = "svr_" + std::to_string(i);
                s.row = doc->GetElementById(p);
                s.name = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_n"));
                s.map = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_m"));
                s.players = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_p"));
                s.ping = VirtualListSlot::EnsureTextChild(doc->GetElementById(p + "_g"));
                s.visible = false;
            }
        }
        servers_list.BindLabels(doc, "servers-window-lbl");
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
                char buf[320];
                std::snprintf(buf, sizeof(buf),
                    "<div id=\"mod_%zu\" class=\"table-row hidden\" data-event-click=\"load_mod_slot(%zu)\">"
                    "<div id=\"mod_%zu_t\" class=\"col-grow\"></div>"
                    "<div id=\"mod_%zu_d\" class=\"col-md\"></div>"
                    "<div class=\"col-sm\">LOAD &gt;</div></div>",
                    i, i, i, i);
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
                s.visible = false;
            }
        }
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
            if (!s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, true); need_layout = true; }
            need_layout |= VirtualListSlot::SetTextFast(s.name, s.cached_name, s.base_name, vis_servers[i].name, false);
            need_layout |= VirtualListSlot::SetTextFast(s.map, s.cached_map, s.base_map, vis_servers[i].map, false);
            need_layout |= VirtualListSlot::SetTextFast(s.players, s.cached_players, s.base_players, vis_servers[i].players, true);
            need_layout |= VirtualListSlot::SetTextFast(s.ping, s.cached_ping, s.base_ping, std::to_string(vis_servers[i].ping) + " ms", true);
        } else {
            if (s.visible) { VirtualListSlot::SetVisible(s.row, s.visible, false); need_layout = true; }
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

void RmlRuntime::Impl::SyncSaveSlots()
{
    for (size_t i = 0; i < kMaxSaveSlots; ++i) {
        auto &s = save_slots[i];
        if (!s.row) continue;
        if (i < vis_saves.size()) {
            const auto &sv = vis_saves[i];
            VirtualListSlot::SetVisible(s.row, s.visible, true);
            VirtualListSlot::SetText(s.label, s.cached_label, sv.label);
            VirtualListSlot::SetText(s.comment, s.cached_comment, sv.comment);
            VirtualListSlot::SetVisible(s.load_btn, s.occupied, sv.occupied);
            VirtualListSlot::SetVisible(s.save_col, s.save_col_vis, in_game);
            VirtualListSlot::SetVisible(s.save_btn, s.writable, in_game && sv.writable);
            VirtualListSlot::SetVisible(s.del_btn, s.deletable, sv.deletable);
        } else {
            VirtualListSlot::SetVisible(s.row, s.visible, false);
        }
    }
}

void RmlRuntime::Impl::SyncModSlots()
{
    for (size_t i = 0; i < kMaxVisibleRows; ++i) {
        auto &s = mod_slots[i];
        if (!s.row) continue;
        if (i < vis_mods.size()) {
            VirtualListSlot::SetVisible(s.row, s.visible, true);
            VirtualListSlot::SetText(s.title, s.cached_title, vis_mods[i].title);
            VirtualListSlot::SetText(s.dir, s.cached_dir, vis_mods[i].dir);
        } else {
            VirtualListSlot::SetVisible(s.row, s.visible, false);
        }
    }
    SetBound(mods_visible_count, static_cast<int>(vis_mods.size()), "mods_visible_count");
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

    std::vector<SettingRowView> next;
    next.reserve(tab_settings[group].size() ? tab_settings[group].size() : 24);
    for (const auto &def : GetSettingDefs()) {
        if (!searching && def.tab != group) continue;
        if (!IsSettingVisibleForCaps(def, profile_caps)) continue;
        if (searching && !ContainsIcase(def.label, settings_filter) &&
            !ContainsIcase(def.desc, settings_filter) &&
            !ContainsIcase(def.key, settings_filter)) {
            continue;
        }
        SettingRowView row;
        row.key = def.key;
        row.label = def.label;
        const char *reason = "";
        row.enabled = Settings_EvaluateDependencyWithHost(def.dep, &eff_ph, &reason);
        row.desc = row.enabled ? def.desc : (reason && reason[0] ? std::string(reason) : std::string(def.desc));
        row.modified = Presets_IsRowModifiedWithHost(pid, def.key, &ph);

        std::string cur = CurrentSettingValue(def);
        row.value_label = cur;
        bool matched = false;
        const bool is_dynamic_choice =
            (std::strcmp(def.key, "ui_theme") == 0 ||
             std::strcmp(def.key, "al_device") == 0 ||
             std::strcmp(def.key, "s_alHrtfId") == 0 ||
             std::strcmp(def.key, "vid_display") == 0 ||
             std::strcmp(def.key, "vid_resolution") == 0 ||
             std::strcmp(def.key, "in_gamepadIndex") == 0);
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
        next.push_back(std::move(row));
    }

    auto &cur_vec = tab_settings[group];
    bool changed = force || !tab_populated[group] || (next.size() != cur_vec.size());
    if (!changed) {
        for (size_t i = 0; i < next.size(); ++i) {
            if (next[i].key != cur_vec[i].key ||
                next[i].value_label != cur_vec[i].value_label ||
                next[i].enabled != cur_vec[i].enabled ||
                next[i].modified != cur_vec[i].modified ||
                next[i].desc != cur_vec[i].desc) {
                changed = true;
                break;
            }
        }
    }
    if (changed) {
        cur_vec = std::move(next);
        tab_populated[group] = true;
        SyncSettingsGroupSlots(group);
        dirty_layout = true;
    }
}

void RmlRuntime::Impl::RebuildSettingsRows()
{
    SyncSettingsTabVisibility();
    const bool searching = !settings_filter.empty();
    if (searching) {
        RebuildSettingsGroup(0, false);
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
        if (ToLowerAscii(m.bsp) == ToLowerAscii(bsp)) {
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
            if (!ContainsIcase(s.name, servers_filter) && !ContainsIcase(s.map, servers_filter))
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
        if (settings_tab == 1) RefreshDisplayList();
        if (settings_tab == 3) RefreshAudioStatus();
        if (settings_tab == 4) RefreshGamepadStatus(true);
        if (settings_tab == 7) RefreshStorageInfo();
        RebuildSettingsRows();
    } else if (screen == "campaigns") {
        if (cap_player_class_h2) {
            const int max_cls = (ui_spec && (ui_spec->caps & FNTECH2_UICAP_H2_SIXTH_CLASS)) ? 6 : 5;
            int cls = std::clamp(std::atoi(GetCvar("cl_playerclass", "1").c_str()), 1, max_cls);
            SetBound(player_h2_class_id, cls, "player_h2_class_id");
            SetBound(player_h2_class_name, std::string(Com_GameUI_HexenClassName(cls)), "player_h2_class_name");
            RefreshSkillLabels();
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

        if (all_maps.empty() && host.fetch_maps) {
            all_maps = host.fetch_maps();
            maps_filter_dirty = true;
        }
        UpdateMapPreviewByBsp(host_map, true);
        prev_host_map = host_map;
        if (all_servers.empty() && host.request_server_refresh) host.request_server_refresh();
        RebuildServersWindow();
    } else if (screen == "saves") {
        if (host.fetch_saves) {
            vis_saves = host.fetch_saves();
            for (auto &sv : vis_saves) {
                if (sv.label.empty())
                    sv.label = sv.slot;
            }
            SyncSaveSlots();
            dirty_layout = true;
        }
    } else if (screen == "demos") {
        if (all_demos.empty() && host.fetch_demos) {
            all_demos = host.fetch_demos();
            demos_filter_dirty = true;
        }
        RebuildDemosWindow();
    } else if (screen == "mods") {
        if (host.fetch_mods) {
            vis_mods = host.fetch_mods();
            SyncModSlots();
            dirty_layout = true;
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
    }

    UpdateShellPromptForScreen();
}

void RmlRuntime::Impl::HandleAction(const std::string &act)
{
    last_activity_sec = host.get_time_sec ? host.get_time_sec() : 0.0;
    const bool is_back = (act == "back" || act == "cancel_quit" || act == "cancel_save_modal");
    if (ui_spec) {
        PlayMenuSound(is_back ? ui_spec->menu_sound_back : ui_spec->menu_sound_select);
    }

    if (act == "resume") {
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
    } else if (act == "cancel_quit") {
        SetBound(quit_modal_open, false, "quit_modal_open");
    } else if (act == "confirm_quit") {
        if (host.exec_cmd) host.exec_cmd("quit\n");
    } else if (act == "back") {
        if (save_modal_open) {
            SetBound(save_modal_open, false, "save_modal_open");
        } else if (quit_modal_open) {
            SetBound(quit_modal_open, false, "quit_modal_open");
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
    } else if (act == "tx_apply") {
        presets_host_t ph = MakePresetsHost();
        uint64_t now_ms = host.get_time_sec ? static_cast<uint64_t>(host.get_time_sec() * 1000.0) : 0ULL;
        SettingsTx_Apply(&tx, now_ms, &ph);
        RefreshScreenData(active_screen);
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
        if (host.exec_cmd && !safe_map.empty()) {
            const int gt_count = (ui_spec && ui_spec->gametype_count > 0) ? ui_spec->gametype_count : 1;
            const int rIdx = std::clamp(host_rules, 0, gt_count - 1);
            const char *rk = (ui_spec && ui_spec->gametype_keys[rIdx]) ? ui_spec->gametype_keys[rIdx] : "dm";
            if (cap_bots) {
                const int needed = std::max(host_maxclients, std::max(host_bots + 1, host_bot_autofill));
                std::string cmd = "set _ui_nextserver \"" + safe_map +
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
                std::string cmd = "set maxclients " + std::to_string(std::clamp(host_maxclients, 2, 32)) +
                    "; set deathmatch " + std::to_string(is_dm) +
                    "; set coop " + std::to_string(is_coop) +
                    "; map \"" + safe_map + "\"\n";
                host.exec_cmd(cmd.c_str());
            }
            if (host.on_close_menu) host.on_close_menu();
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
            if (ToLowerAscii(cur) == ToLowerAscii(choices[i].first)) {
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
    } else if (field == "hand") {
        player_hand = (player_hand + dir + 3) % 3;
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%d", player_hand);
        SetCvar("hand", buf);
    } else if (field == "rail") {
        static const char *const kColors[] = { "blue", "cyan", "green", "yellow", "red", "magenta", "white" };
        int n = static_cast<int>(sizeof(kColors) / sizeof(kColors[0]));
        int idx = 0;
        for (int i = 0; i < n; ++i) {
            if (ToLowerAscii(player_rail_color) == kColors[i]) { idx = i; break; }
        }
        idx = (idx + dir + n) % n;
        SetCvar("cl_railcore_color", kColors[idx]);
    }
    RefreshScreenData(active_screen.empty() ? "player" : active_screen);
}

} // namespace fntech2::ui
