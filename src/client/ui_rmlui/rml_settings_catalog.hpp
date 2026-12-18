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
#include "common/game_ui_spec.h"

#include <string>
#include <utility>
#include <vector>

namespace fntech2::ui {

struct SettingDef {
    const char *key;
    const char *label;
    const char *desc;
    int tab; /* 1=Display, 2=Graphics, 3=Audio, 4=Controls, 5=Gameplay/HUD, 6=Accessibility */
    bool display_tx;
    bool snd_restart;
    settings_dep_kind_t dep;
    std::vector<std::pair<const char *, const char *>> choices; /* (value, label) */
    fntech2_ui_caps_t required_caps = FNTECH2_UICAP_NONE;
    fntech2_ui_caps_t excluded_caps = FNTECH2_UICAP_NONE;
    const char *subcat = "all";
};

struct KeyBindDef {
    const char *cmd;
    const char *label;
    const char *desc;
    const char *category; /* "combat", "weapons", "utility", "legacy" */
    fntech2_ui_caps_t required_caps = FNTECH2_UICAP_NONE;
    fntech2_ui_caps_t excluded_caps = FNTECH2_UICAP_NONE;
};

const std::vector<SettingDef> &GetSettingDefs();
bool IsSettingVisibleForCaps(const SettingDef &def, fntech2_ui_caps_t profile_caps);
std::string LookupSettingDesc(const std::string &key);

const std::vector<KeyBindDef> &GetKeyBindDefs(fntech2_ui_caps_t caps);
bool IsKeyBindVisibleForCaps(const KeyBindDef &def, fntech2_ui_caps_t profile_caps);

} // namespace fntech2::ui
