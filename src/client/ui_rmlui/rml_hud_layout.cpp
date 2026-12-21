/*
Copyright (C) 2026 fnTech2 Contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "rml_hud_layout.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace fntech2::ui {

namespace {

std::string LowerAscii(const std::string &in)
{
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) {
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : static_cast<char>(c));
    }
    return out;
}

bool IsQ1CenteredProfile(const std::string &prof)
{
    const std::string p = LowerAscii(prof);
    return p == "q1" || p == "q1re" || p == "qw" || p == "hexen2" || p == "hw";
}

} // namespace

const char *HudZoneKey(HudZone z)
{
    switch (z) {
    case HudZone::TopLeft:      return "tl";
    case HudZone::TopCenter:    return "tc";
    case HudZone::TopRight:     return "tr";
    case HudZone::MidLeft:      return "ml";
    case HudZone::MidRight:     return "mr";
    case HudZone::BottomLeft:   return "bl";
    case HudZone::BottomCenter: return "bc";
    case HudZone::BottomRight:  return "br";
    default:                    return "bl";
    }
}

const char *HudZoneLabel(HudZone z)
{
    switch (z) {
    case HudZone::TopLeft:      return "Top Left";
    case HudZone::TopCenter:    return "Top Center";
    case HudZone::TopRight:     return "Top Right";
    case HudZone::MidLeft:      return "Mid Left";
    case HudZone::MidRight:     return "Mid Right";
    case HudZone::BottomLeft:   return "Bottom Left";
    case HudZone::BottomCenter: return "Bottom Center";
    case HudZone::BottomRight:  return "Bottom Right";
    default:                    return "Bottom Left";
    }
}

bool ParseHudZone(const std::string &s, HudZone &out)
{
    const std::string k = LowerAscii(s);
    if (k == "tl" || k == "top_left" || k == "topleft")             { out = HudZone::TopLeft; return true; }
    if (k == "tc" || k == "top_center" || k == "topcenter")         { out = HudZone::TopCenter; return true; }
    if (k == "tr" || k == "top_right" || k == "topright")           { out = HudZone::TopRight; return true; }
    if (k == "ml" || k == "mid_left" || k == "midleft")             { out = HudZone::MidLeft; return true; }
    if (k == "mr" || k == "mid_right" || k == "midright")           { out = HudZone::MidRight; return true; }
    if (k == "bl" || k == "bottom_left" || k == "bottomleft")       { out = HudZone::BottomLeft; return true; }
    if (k == "bc" || k == "bottom_center" || k == "bottomcenter")   { out = HudZone::BottomCenter; return true; }
    if (k == "br" || k == "bottom_right" || k == "bottomright")     { out = HudZone::BottomRight; return true; }
    return false;
}

const char *HudWidgetKey(HudWidgetId id)
{
    switch (id) {
    case HudWidgetId::Vitals:      return "vitals";
    case HudWidgetId::Ammo:        return "ammo";
    case HudWidgetId::Map:         return "map";
    case HudWidgetId::Telemetry:   return "telemetry";
    case HudWidgetId::Banner:      return "banner";
    case HudWidgetId::Chat:        return "chat";
    case HudWidgetId::Centerprint: return "centerprint";
    case HudWidgetId::Extras:      return "extras";
    case HudWidgetId::Subtitles:   return "subtitles";
    default:                       return "vitals";
    }
}

const char *HudWidgetLabel(HudWidgetId id)
{
    switch (id) {
    case HudWidgetId::Vitals:      return "Vitals (Health / Armor)";
    case HudWidgetId::Ammo:        return "Weapon & Ammo";
    case HudWidgetId::Map:         return "Map Title";
    case HudWidgetId::Telemetry:   return "Telemetry Strip";
    case HudWidgetId::Banner:      return "Match / Boss Banner";
    case HudWidgetId::Chat:        return "Chat & Notifications";
    case HudWidgetId::Centerprint: return "Centerprint / Objectives";
    case HudWidgetId::Extras:      return "Game Extras & Pickups";
    case HudWidgetId::Subtitles:   return "Closed Captions";
    default:                       return "Widget";
    }
}

const char *HudWidgetDesc(HudWidgetId id)
{
    switch (id) {
    case HudWidgetId::Vitals:
        return "Health, armor, mana, CO2, or party vitals cards. Pairs automatically with Ammo when sharing Bottom Center.";
    case HudWidgetId::Ammo:
        return "Active ammo, magazine clip, cash, frags, or offensive mana readout.";
    case HudWidgetId::Map:
        return "Current level name badge (configurable as Always, Entry Toast, or Off).";
    case HudWidgetId::Telemetry:
        return "Unified FPS, frametime, speedometer, level timer, kills/secrets, and net stats row.";
    case HudWidgetId::Banner:
        return "Team scoreboards, Siege status, round timers, and Q2RE boss health bars.";
    case HudWidgetId::Chat:
        return "Scrollable chat and notification feed with integrated SAY / TEAM input bar.";
    case HudWidgetId::Centerprint:
        return "Mission objectives, server announcements, and centerprint messages.";
    case HudWidgetId::Extras:
        return "Keys, runes, powerup timers, pickup pills, stealth gauge, sidekicks, and Q1 weapon strip.";
    case HudWidgetId::Subtitles:
        return "Spoken dialogue captions and important audio cues.";
    default:
        return "";
    }
}

bool ParseHudWidgetId(const std::string &s, HudWidgetId &out)
{
    const std::string k = LowerAscii(s);
    for (int i = 0; i < static_cast<int>(HudWidgetId::Count); ++i) {
        HudWidgetId id = static_cast<HudWidgetId>(i);
        if (k == HudWidgetKey(id)) {
            out = id;
            return true;
        }
    }
    return false;
}

bool HudWidgetAllowsZone(HudWidgetId id, HudZone z)
{
    switch (id) {
    case HudWidgetId::Vitals:
        return z == HudZone::BottomLeft || z == HudZone::BottomCenter ||
               z == HudZone::BottomRight || z == HudZone::TopLeft;
    case HudWidgetId::Ammo:
        return z == HudZone::BottomRight || z == HudZone::BottomCenter ||
               z == HudZone::BottomLeft || z == HudZone::TopRight;
    case HudWidgetId::Map:
        return z == HudZone::TopLeft || z == HudZone::TopCenter || z == HudZone::TopRight;
    case HudWidgetId::Telemetry:
        return z == HudZone::TopRight || z == HudZone::TopLeft || z == HudZone::TopCenter ||
               z == HudZone::BottomRight || z == HudZone::BottomLeft;
    case HudWidgetId::Banner:
        return z == HudZone::TopCenter || z == HudZone::TopLeft || z == HudZone::TopRight;
    case HudWidgetId::Chat:
        return z == HudZone::BottomLeft || z == HudZone::TopLeft || z == HudZone::MidLeft ||
               z == HudZone::BottomRight || z == HudZone::MidRight;
    case HudWidgetId::Centerprint:
        return z == HudZone::TopCenter || z == HudZone::BottomCenter;
    case HudWidgetId::Extras:
        return z == HudZone::BottomCenter || z == HudZone::BottomLeft || z == HudZone::BottomRight ||
               z == HudZone::TopLeft || z == HudZone::TopRight ||
               z == HudZone::MidLeft || z == HudZone::MidRight;
    case HudWidgetId::Subtitles:
        return z == HudZone::BottomCenter || z == HudZone::TopCenter;
    default:
        return false;
    }
}

std::vector<HudZone> HudWidgetValidZones(HudWidgetId id)
{
    std::vector<HudZone> out;
    for (int i = 0; i < static_cast<int>(HudZone::Count); ++i) {
        HudZone z = static_cast<HudZone>(i);
        if (HudWidgetAllowsZone(id, z))
            out.push_back(z);
    }
    return out;
}

int ClampHudWidgetScalePct(int pct)
{
    static constexpr int kAllowed[] = { 80, 90, 100, 110, 125 };
    int best = 100;
    int best_diff = 10000;
    for (int v : kAllowed) {
        int d = std::abs(pct - v);
        if (d < best_diff) {
            best_diff = d;
            best = v;
        }
    }
    return best;
}

HudLayoutPlan BuildDefaultHudPlan(const std::string &hud_layout,
                                  const std::string &hud_mode,
                                  const std::string &profile_key,
                                  const std::string &chat_pos)
{
    HudLayoutPlan plan;
    const std::string lay = LowerAscii(hud_layout);
    const std::string mode = LowerAscii(hud_mode);

    const bool is_comp = (mode == "competitive");
    const bool is_centered = is_comp || lay == "centered" || lay == "compact" ||
                             ((lay.empty() || lay == "auto") && IsQ1CenteredProfile(profile_key));

    plan.At(HudWidgetId::Vitals)      = { true, is_centered ? HudZone::BottomCenter : HudZone::BottomLeft, 100 };
    plan.At(HudWidgetId::Ammo)        = { true, is_centered ? HudZone::BottomCenter : HudZone::BottomRight, 100 };
    plan.At(HudWidgetId::Map)         = { true, HudZone::TopLeft, 100 };
    plan.At(HudWidgetId::Telemetry)   = { true, HudZone::TopRight, 100 };
    plan.At(HudWidgetId::Banner)      = { true, HudZone::TopCenter, 100 };
    plan.At(HudWidgetId::Chat)        = { true, HudZone::BottomLeft, 100 };
    plan.At(HudWidgetId::Centerprint) = { true, HudZone::TopCenter, 100 };
    plan.At(HudWidgetId::Extras)      = { true, HudZone::BottomCenter, 100 };
    plan.At(HudWidgetId::Subtitles)   = { true, HudZone::BottomCenter, 100 };

    /* Honor explicit ui_chat_pos when not "auto" */
    const std::string cp = LowerAscii(chat_pos);
    if (!cp.empty() && cp != "auto") {
        HudZone cz = HudZone::BottomLeft;
        if (ParseHudZone(cp, cz) && HudWidgetAllowsZone(HudWidgetId::Chat, cz)) {
            plan.At(HudWidgetId::Chat).zone = cz;
        }
    } else if (!is_centered) {
        /* Under split layout, Chat stacks cleanly in Bottom Left above Health/Armor;
         * under centered / competitive layout, Bottom Left is wide open! */
        plan.At(HudWidgetId::Chat).zone = HudZone::BottomLeft;
    }

    return plan;
}

void ApplyHudCustomString(HudLayoutPlan &plan, const std::string &custom_str)
{
    if (custom_str.empty())
        return;

    size_t pos = 0;
    while (pos < custom_str.size()) {
        size_t semi = custom_str.find(';', pos);
        if (semi == std::string::npos) semi = custom_str.size();
        std::string entry = custom_str.substr(pos, semi - pos);
        pos = semi + 1;

        size_t eq = entry.find('=');
        if (eq == std::string::npos || eq == 0)
            continue;
        std::string wkey = entry.substr(0, eq);
        std::string val  = entry.substr(eq + 1);

        HudWidgetId wid = HudWidgetId::Vitals;
        if (!ParseHudWidgetId(wkey, wid))
            continue;

        /* Format: <zone>:<vis 0|1>:<scale_pct> */
        size_t c1 = val.find(':');
        std::string z_tok = (c1 == std::string::npos) ? val : val.substr(0, c1);
        HudZone z = plan.At(wid).zone;
        if (!z_tok.empty()) {
            if (!ParseHudZone(z_tok, z) || !HudWidgetAllowsZone(wid, z))
                continue;
            plan.At(wid).zone = z;
        }
        if (c1 != std::string::npos) {
            size_t c2 = val.find(':', c1 + 1);
            std::string vis_tok = (c2 == std::string::npos)
                ? val.substr(c1 + 1)
                : val.substr(c1 + 1, c2 - c1 - 1);
            if (vis_tok == "0" || vis_tok == "false")
                plan.At(wid).visible = false;
            else if (vis_tok == "1" || vis_tok == "true")
                plan.At(wid).visible = true;

            if (c2 != std::string::npos) {
                std::string sc_tok = val.substr(c2 + 1);
                int parsed = 0;
                if (std::sscanf(sc_tok.c_str(), "%d", &parsed) == 1 && parsed >= 50 && parsed <= 200) {
                    plan.At(wid).scale_pct = ClampHudWidgetScalePct(parsed);
                }
            }
        }
    }
}

std::string SerializeHudCustomDiff(const HudLayoutPlan &plan, const HudLayoutPlan &base_plan)
{
    std::string out;
    char buf[64];
    for (int i = 0; i < static_cast<int>(HudWidgetId::Count); ++i) {
        HudWidgetId id = static_cast<HudWidgetId>(i);
        const auto &cur = plan.At(id);
        const auto &def = base_plan.At(id);
        if (cur == def)
            continue;
        if (!out.empty())
            out.push_back(';');
        std::snprintf(buf, sizeof(buf), "%s=%s:%d:%d",
                      HudWidgetKey(id),
                      HudZoneKey(cur.zone),
                      cur.visible ? 1 : 0,
                      ClampHudWidgetScalePct(cur.scale_pct));
        out += buf;
    }
    return out;
}

std::string SerializeHudCustomFull(const HudLayoutPlan &plan)
{
    std::string out;
    char buf[64];
    for (int i = 0; i < static_cast<int>(HudWidgetId::Count); ++i) {
        HudWidgetId id = static_cast<HudWidgetId>(i);
        const auto &cur = plan.At(id);
        if (!out.empty())
            out.push_back(';');
        std::snprintf(buf, sizeof(buf), "%s=%s:%d:%d",
                      HudWidgetKey(id),
                      HudZoneKey(cur.zone),
                      cur.visible ? 1 : 0,
                      ClampHudWidgetScalePct(cur.scale_pct));
        out += buf;
    }
    return out;
}

const std::vector<HudDesignerPresetDef> &GetHudDesignerPresets()
{
    static const std::vector<HudDesignerPresetDef> kPresets = {
        {
            "default", "Game Default",
            "Authentic per-game visual layout, theme, and typography",
            "modern", "auto", "modern", "themed", "auto", "auto", "1", "auto", "2", ""
        },
        {
            "split", "Classic Split",
            "Corner-anchored vitals & ammo, bottom-left chat, Quake 3 timed bar",
            "modern", "split", "modern", "themed", "auto", "slim", "1", "bl", "2", ""
        },
        {
            "arena", "Arena Centered",
            "Quake-style centered bottom dock, top-left chat feed, right weapon bar",
            "modern", "centered", "modern", "themed", "auto", "thick", "3", "tl", "2",
            "vitals=bc:1:100;ammo=bc:1:100;chat=tl:1:100;extras=bc:1:100"
        },
        {
            "esports", "Esports Pro",
            "High-visibility competitive cluster, mono numerals, bottom static bar",
            "competitive", "centered", "modern_mono", "minimal", "cyan", "slim", "2", "bl", "1",
            "vitals=bc:1:100;ammo=bc:1:100;chat=bl:1:90;telemetry=tr:1:100"
        },
        {
            "tactical", "Tactical Glass",
            "Frosted glass panels, mid-left comms feed, thick gauges, right bar",
            "modern", "split", "modern", "glass", "emerald", "thick", "3", "ml", "2",
            "vitals=bl:1:100;ammo=br:1:100;chat=ml:1:100"
        },
        {
            "streamer", "Clean Minimal",
            "Unobtrusive borderless vitals, entry-toast map, compact glass chat",
            "minimal", "compact", "modern", "glass", "auto", "off", "1", "bl", "1",
            "vitals=bc:1:90;ammo=bc:1:90;chat=bl:1:90;map=tl:1:90"
        }
    };
    return kPresets;
}

const HudDesignerPresetDef *FindHudDesignerPreset(const std::string &id)
{
    const std::string key = LowerAscii(id);
    for (const auto &p : GetHudDesignerPresets()) {
        if (key == p.id)
            return &p;
    }
    return nullptr;
}

} // namespace fntech2::ui
