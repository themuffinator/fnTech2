/*
Copyright (C) 2026 fnTech2 Contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <array>
#include <string>
#include <vector>

namespace fntech2::ui {

enum class HudZone : int {
    TopLeft = 0,
    TopCenter = 1,
    TopRight = 2,
    MidLeft = 3,
    MidRight = 4,
    BottomLeft = 5,
    BottomCenter = 6,
    BottomRight = 7,
    Count = 8
};

enum class HudWidgetId : int {
    Vitals = 0,
    Ammo = 1,
    Map = 2,
    Telemetry = 3,
    Banner = 4,
    Chat = 5,
    Centerprint = 6,
    Extras = 7,
    Subtitles = 8,
    Count = 9
};

struct HudWidgetPlacement {
    bool visible = true;
    HudZone zone = HudZone::BottomLeft;
    int scale_pct = 100; /* 80, 90, 100, 110, 125 */

    bool operator==(const HudWidgetPlacement &o) const
    {
        return visible == o.visible && zone == o.zone && scale_pct == o.scale_pct;
    }
    bool operator!=(const HudWidgetPlacement &o) const { return !(*this == o); }
};

struct HudLayoutPlan {
    std::array<HudWidgetPlacement, static_cast<size_t>(HudWidgetId::Count)> widgets{};

    HudWidgetPlacement &At(HudWidgetId id)
    {
        return widgets[static_cast<size_t>(id)];
    }
    const HudWidgetPlacement &At(HudWidgetId id) const
    {
        return widgets[static_cast<size_t>(id)];
    }
};

struct HudDesignerPresetDef {
    const char *id;
    const char *name;
    const char *summary;
    const char *hud_mode;
    const char *hud_layout;
    const char *hud_font;
    const char *hud_bg;
    const char *hud_accent;
    const char *bar_style;
    const char *weapon_bar;
    const char *chat_pos;
    const char *show_map;
    const char *custom;
};

const char *HudZoneKey(HudZone z);
const char *HudZoneLabel(HudZone z);
bool ParseHudZone(const std::string &s, HudZone &out);

const char *HudWidgetKey(HudWidgetId id);
const char *HudWidgetLabel(HudWidgetId id);
const char *HudWidgetDesc(HudWidgetId id);
bool ParseHudWidgetId(const std::string &s, HudWidgetId &out);

bool HudWidgetAllowsZone(HudWidgetId id, HudZone z);
std::vector<HudZone> HudWidgetValidZones(HudWidgetId id);
int ClampHudWidgetScalePct(int pct);

HudLayoutPlan BuildDefaultHudPlan(const std::string &hud_layout,
                                  const std::string &hud_mode,
                                  const std::string &profile_key,
                                  const std::string &chat_pos);

void ApplyHudCustomString(HudLayoutPlan &plan, const std::string &custom_str);
std::string SerializeHudCustomDiff(const HudLayoutPlan &plan, const HudLayoutPlan &base_plan);
std::string SerializeHudCustomFull(const HudLayoutPlan &plan);

const std::vector<HudDesignerPresetDef> &GetHudDesignerPresets();
const HudDesignerPresetDef *FindHudDesignerPreset(const std::string &id);

} // namespace fntech2::ui
