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

#include "common/game_theme_palette.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace fntech2::ui {

struct ThemeRgb {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
};

struct ResolvedThemeTokens {
    fntech2_ui_theme_family_t family = FNTECH2_UI_FAMILY_INDUSTRIAL;
    std::string family_key = "industrial";
    std::string family_label = "Industrial";
    std::string resolved_key = "q2";
    std::string texture_key = "q2";
    bool has_bar_chrome = false;

    /* Raw & contrast-checked semantic colors */
    ThemeRgb bg_top{};
    ThemeRgb bg_bot{};
    ThemeRgb accent{};
    ThemeRgb accent_bright{};
    ThemeRgb accent_dim{};
    ThemeRgb accent_text{};   /* WCAG >= 4.5:1 against dark card surface */
    ThemeRgb accent_fg{};     /* WCAG >= 4.5:1 text on solid accent buttons */
    ThemeRgb accent2{};
    ThemeRgb rim{};
    ThemeRgb surface{};

    /* Geometry & visual family typography traits */
    float radius_card_dp = 8.0f;
    float radius_btn_dp = 6.0f;
    float radius_row_dp = 4.0f;
    float radius_chip_dp = 4.0f;
    float border_w_dp = 1.0f;
    float hero_border_w_dp = 4.0f;
    float title_tracking_dp = 1.2f;
    uint8_t glow_alpha = 0;

    /* Derived WCAG diagnostics */
    double accent_fg_contrast = 0.0;
    double accent_text_contrast = 0.0;
};

/* Compute WCAG 2.1 relative luminance and contrast ratio (1.0 .. 21.0). */
double ThemeRelativeLuminance(ThemeRgb c);
double ThemeContrastRatio(ThemeRgb a, ThemeRgb b);

/*
 * Resolve complete design tokens for an active profile key and `ui_theme` cvar.
 * `ui_theme` accepts:
 *   - "" or "auto": follow active profile
 *   - "engine": neutral fnTech2 default
 *   - family key: "industrial", "gothic", "noir_cyber", "tactical", "arcade_indie"
 *   - any registered profile key/alias (e.g., "q2re", "hexen2", "heretic2", "kingpin")
 */
ResolvedThemeTokens ResolveThemeTokens(const std::string &profile_key,
                                       const std::string &ui_theme_cvar);

/*
 * Synthesize virtual `ui/theme.rcss` containing `body { --ui-*: ... }` custom
 * properties, optional sandboxed `ui/theme_override.rcss`, and high-precedence
 * `@media (theme: opaque-backing|high-contrast|reduced-motion)` accessibility blocks.
 */
std::string SynthesizeThemeRcss(const ResolvedThemeTokens &tokens,
                                const std::string &override_rcss = {},
                                bool enable_textures = true);

/* Display choices for the Accessibility / Appearance `ui_theme` setting row. */
std::vector<std::pair<std::string, std::string>> BuildThemeSettingChoices(
    const std::string &current_value);

} // namespace fntech2::ui
