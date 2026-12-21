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

#include "rml_theme.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace fntech2::ui {

namespace {

uint8_t FloatToByte(float v)
{
    return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

ThemeRgb PaletteToRgb(const float rgba[4])
{
    return { FloatToByte(rgba[0]), FloatToByte(rgba[1]), FloatToByte(rgba[2]) };
}

ThemeRgb MixRgb(ThemeRgb a, ThemeRgb b, float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    auto lerp_u8 = [t](uint8_t x, uint8_t y) -> uint8_t {
        float v = static_cast<float>(x) + (static_cast<float>(y) - static_cast<float>(x)) * t;
        return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 255.0f)));
    };
    return { lerp_u8(a.r, b.r), lerp_u8(a.g, b.g), lerp_u8(a.b, b.b) };
}

std::string FormatRgba(ThemeRgb c, int alpha)
{
    alpha = std::clamp(alpha, 0, 255);
    char buf[48];
    std::snprintf(buf, sizeof(buf), "rgba(%u, %u, %u, %d)",
                  static_cast<unsigned>(c.r),
                  static_cast<unsigned>(c.g),
                  static_cast<unsigned>(c.b),
                  alpha);
    return std::string(buf);
}

std::string FormatHex(ThemeRgb c)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x",
                  static_cast<unsigned>(c.r),
                  static_cast<unsigned>(c.g),
                  static_cast<unsigned>(c.b));
    return std::string(buf);
}

std::string LowerTrim(const std::string &in)
{
    size_t start = 0;
    while (start < in.size() && std::isspace(static_cast<unsigned char>(in[start])))
        ++start;
    size_t end = in.size();
    while (end > start && std::isspace(static_cast<unsigned char>(in[end - 1])))
        --end;
    std::string out;
    out.reserve(end - start);
    for (size_t i = start; i < end; ++i) {
        unsigned char c = static_cast<unsigned char>(in[i]);
        out.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c));
    }
    return out;
}

const char *FamilyDisplayLabel(fntech2_ui_theme_family_t family)
{
    switch (family) {
    case FNTECH2_UI_FAMILY_INDUSTRIAL:   return "Industrial";
    case FNTECH2_UI_FAMILY_GOTHIC:       return "Gothic";
    case FNTECH2_UI_FAMILY_NOIR_CYBER:   return "Noir / Cyber";
    case FNTECH2_UI_FAMILY_TACTICAL:     return "Tactical";
    case FNTECH2_UI_FAMILY_ARCADE_INDIE: return "Arcade / Indie";
    case FNTECH2_UI_FAMILY_ENGINE:
    default:                             return "fnTech2 Engine";
    }
}

fntech2_profile_id_t RepresentativeProfileForFamily(fntech2_ui_theme_family_t family)
{
    switch (family) {
    case FNTECH2_UI_FAMILY_INDUSTRIAL:   return FNTECH2_PROFILE_Q2;
    case FNTECH2_UI_FAMILY_GOTHIC:       return FNTECH2_PROFILE_Q1;
    case FNTECH2_UI_FAMILY_NOIR_CYBER:   return FNTECH2_PROFILE_ANACHRONOX;
    case FNTECH2_UI_FAMILY_TACTICAL:     return FNTECH2_PROFILE_UFOAI;
    case FNTECH2_UI_FAMILY_ARCADE_INDIE: return FNTECH2_PROFILE_PAINTBALL2;
    case FNTECH2_UI_FAMILY_ENGINE:
    default:                             return FNTECH2_PROFILE_INVALID;
    }
}

void ApplyFamilyGeometry(ResolvedThemeTokens &t)
{
    /* QuakeWorld uses crisp competitive forged-steel geometry rather than rounded arcade pills */
    if (t.resolved_key == "qw") {
        t.radius_card_dp    = 2.0f;
        t.radius_btn_dp     = 2.0f;
        t.radius_row_dp     = 1.5f;
        t.radius_chip_dp    = 1.5f;
        t.border_w_dp       = 1.5f;
        t.hero_border_w_dp  = 4.0f;
        t.title_tracking_dp = 2.0f;
        t.glow_alpha        = 42;
        return;
    }

    switch (t.family) {
    case FNTECH2_UI_FAMILY_INDUSTRIAL:
        t.radius_card_dp    = 3.0f;
        t.radius_btn_dp     = 3.0f;
        t.radius_row_dp     = 2.0f;
        t.radius_chip_dp    = 2.0f;
        t.border_w_dp       = 1.0f;
        t.hero_border_w_dp  = 4.0f;
        t.title_tracking_dp = 1.8f;
        t.glow_alpha        = 34;
        break;
    case FNTECH2_UI_FAMILY_GOTHIC:
        t.radius_card_dp    = 2.0f;
        t.radius_btn_dp     = 1.5f;
        t.radius_row_dp     = 1.5f;
        t.radius_chip_dp    = 1.5f;
        t.border_w_dp       = 1.5f;
        t.hero_border_w_dp  = 4.0f;
        t.title_tracking_dp = 2.4f;
        t.glow_alpha        = 48;
        break;
    case FNTECH2_UI_FAMILY_NOIR_CYBER:
        t.radius_card_dp    = 3.0f;
        t.radius_btn_dp     = 3.0f;
        t.radius_row_dp     = 2.0f;
        t.radius_chip_dp    = 2.0f;
        t.border_w_dp       = 1.0f;
        t.hero_border_w_dp  = 4.0f;
        t.title_tracking_dp = 2.0f;
        t.glow_alpha        = 72;
        break;
    case FNTECH2_UI_FAMILY_TACTICAL:
        t.radius_card_dp    = 1.5f;
        t.radius_btn_dp     = 1.5f;
        t.radius_row_dp     = 1.0f;
        t.radius_chip_dp    = 1.0f;
        t.border_w_dp       = 1.0f;
        t.hero_border_w_dp  = 3.0f;
        t.title_tracking_dp = 1.6f;
        t.glow_alpha        = 28;
        break;
    case FNTECH2_UI_FAMILY_ARCADE_INDIE:
        t.radius_card_dp    = 7.0f;
        t.radius_btn_dp     = 6.0f;
        t.radius_row_dp     = 5.0f;
        t.radius_chip_dp    = 6.0f;
        t.border_w_dp       = 1.5f;
        t.hero_border_w_dp  = 5.0f;
        t.title_tracking_dp = 1.1f;
        t.glow_alpha        = 50;
        break;
    case FNTECH2_UI_FAMILY_ENGINE:
    default:
        t.radius_card_dp    = 4.0f;
        t.radius_btn_dp     = 3.0f;
        t.radius_row_dp     = 3.0f;
        t.radius_chip_dp    = 3.0f;
        t.border_w_dp       = 1.0f;
        t.hero_border_w_dp  = 4.0f;
        t.title_tracking_dp = 1.6f;
        t.glow_alpha        = 32;
        break;
    }
}

/* Lighten color progressively toward white until contrast >= min_ratio on `bg`. */
ThemeRgb EnsureMinContrastOnDark(ThemeRgb fg, ThemeRgb bg, double min_ratio)
{
    if (ThemeContrastRatio(fg, bg) >= min_ratio)
        return fg;
    const ThemeRgb kWhite{ 248, 250, 252 };
    ThemeRgb best = fg;
    for (int step = 1; step <= 20; ++step) {
        ThemeRgb cand = MixRgb(fg, kWhite, static_cast<float>(step) * 0.05f);
        best = cand;
        if (ThemeContrastRatio(cand, bg) >= min_ratio)
            break;
    }
    return best;
}

/* Adjust primary button fill if needed so either dark or white text meets >= 4.5:1 WCAG AA. */
ThemeRgb PickBestForeground(ThemeRgb bg, double &out_ratio)
{
    const ThemeRgb kDark{ 10, 14, 20 };
    const ThemeRgb kLight{ 248, 250, 252 };
    const double c_dark = ThemeContrastRatio(kDark, bg);
    const double c_light = ThemeContrastRatio(kLight, bg);
    if (c_dark >= c_light) {
        out_ratio = c_dark;
        return kDark;
    }
    out_ratio = c_light;
    return kLight;
}

} // namespace

double ThemeRelativeLuminance(ThemeRgb c)
{
    auto lin = [](uint8_t ch) -> double {
        double s = static_cast<double>(ch) / 255.0;
        return (s <= 0.04045) ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b);
}

double ThemeContrastRatio(ThemeRgb a, ThemeRgb b)
{
    const double la = ThemeRelativeLuminance(a);
    const double lb = ThemeRelativeLuminance(b);
    const double hi = std::max(la, lb);
    const double lo = std::min(la, lb);
    return (hi + 0.05) / (lo + 0.05);
}

ResolvedThemeTokens ResolveThemeTokens(const std::string &profile_key,
                                       const std::string &ui_theme_cvar)
{
    const std::string pref = LowerTrim(ui_theme_cvar);
    const fntech2_theme_palette_t *pal = nullptr;
    fntech2_ui_theme_family_t family_override = FNTECH2_UI_FAMILY_COUNT;

    if (pref.empty() || pref == "auto") {
        pal = Com_GameTheme_PaletteByKey(profile_key.c_str());
    } else if (pref == "engine" || pref == "default" || pref == "fntech2") {
        pal = Com_GameTheme_PaletteById(FNTECH2_PROFILE_INVALID);
    } else if (Com_GameTheme_FindFamilyByKey(pref.c_str(), &family_override)) {
        pal = Com_GameTheme_PaletteById(RepresentativeProfileForFamily(family_override));
    } else {
        /* Try direct profile key/alias lookup; fall back to active profile if unknown */
        const fntech2_theme_palette_t *cand = Com_GameTheme_PaletteByKey(pref.c_str());
        if (cand && cand->id != FNTECH2_PROFILE_INVALID) {
            pal = cand;
        } else {
            pal = Com_GameTheme_PaletteByKey(profile_key.c_str());
        }
    }

    if (!pal) {
        pal = Com_GameTheme_PaletteById(FNTECH2_PROFILE_INVALID);
    }

    ResolvedThemeTokens t{};
    t.family = (family_override < FNTECH2_UI_FAMILY_COUNT) ? family_override : pal->family;
    t.family_key = Com_GameTheme_FamilyKey(t.family);
    t.family_label = FamilyDisplayLabel(t.family);
    t.resolved_key = pal->key ? pal->key : "engine";

    /* Resolve bespoke texture pack key (zero-duplication Quake-family sharing:
     * q1 & q1re share "q1"; qw uses "qw"; q2, q2re, q2-demo, q2-test, kmq2 share "q2";
     * all other profiles inherit their visual family pack). When a user explicitly
     * picks a generic visual family override (e.g. "gothic" or "industrial"), honor
     * that family pack cleanly. */
    if (family_override < FNTECH2_UI_FAMILY_COUNT) {
        t.texture_key = t.family_key;
        t.has_bar_chrome = false;
    } else if (t.resolved_key == "q1" || t.resolved_key == "q1re") {
        t.texture_key = "q1";
        t.has_bar_chrome = true;
    } else if (t.resolved_key == "qw") {
        t.texture_key = "qw";
        t.has_bar_chrome = true;
    } else if (t.resolved_key == "q2" || t.resolved_key == "q2re" ||
               t.resolved_key == "q2-demo" || t.resolved_key == "q2-test" ||
               t.resolved_key == "kmq2") {
        t.texture_key = "q2";
        t.has_bar_chrome = true;
    } else {
        t.texture_key = t.family_key;
        t.has_bar_chrome = false;
    }

    t.bg_top  = PaletteToRgb(pal->bg_top);
    t.bg_bot  = PaletteToRgb(pal->bg_bot);
    t.accent  = PaletteToRgb(pal->accent);
    t.accent2 = PaletteToRgb(pal->accent2);
    t.rim     = PaletteToRgb(pal->rim);

    /* Deep, readable card surface derived cleanly from the profile's bg_bot + bg_top */
    const ThemeRgb kDeepBlack{ 8, 10, 14 };
    t.surface = MixRgb(kDeepBlack, MixRgb(t.bg_bot, t.bg_top, 0.32f), 0.72f);

    /* Accent shades */
    const ThemeRgb kBrightWhite{ 252, 250, 244 };
    t.accent_bright = MixRgb(t.accent, kBrightWhite, 0.34f);
    t.accent_dim    = MixRgb(t.accent, t.bg_bot, 0.24f);

    /* Ensure primary button fill (`accent_dim`) has >= 4.5:1 WCAG AA contrast with its text */
    double fg_ratio = 0.0;
    t.accent_fg = PickBestForeground(t.accent_dim, fg_ratio);
    if (fg_ratio < 4.5) {
        /* Push button fill slightly brighter (for dark text) or darker (for white text) */
        const bool use_dark_text = (ThemeContrastRatio(ThemeRgb{ 10, 14, 20 }, t.accent_dim) >=
                                    ThemeContrastRatio(ThemeRgb{ 248, 250, 252 }, t.accent_dim));
        const ThemeRgb target = use_dark_text ? kBrightWhite : ThemeRgb{ 12, 14, 18 };
        for (int s = 1; s <= 12; ++s) {
            ThemeRgb cand = MixRgb(t.accent_dim, target, static_cast<float>(s) * 0.06f);
            double r = 0.0;
            ThemeRgb fg = PickBestForeground(cand, r);
            t.accent_dim = cand;
            t.accent_fg = fg;
            fg_ratio = r;
            if (r >= 4.5) break;
        }
    }
    t.accent_fg_contrast = fg_ratio;

    /* Accent-colored readable text on dark card/pill surfaces must clear WCAG AA (>= 4.5:1) */
    t.accent_text = EnsureMinContrastOnDark(MixRgb(t.accent, t.accent2, 0.35f), t.surface, 5.2);
    t.accent_text_contrast = ThemeContrastRatio(t.accent_text, t.surface);

    ApplyFamilyGeometry(t);
    if (t.resolved_key == "gravitybone" || t.resolved_key == "tfol") {
        t.radius_card_dp = t.radius_btn_dp = t.radius_row_dp = t.radius_chip_dp = 0.0f;
        t.border_w_dp = 1.0f;
        t.title_tracking_dp = 3.0f;
        t.glow_alpha = 0;
    }
    return t;
}

std::string SynthesizeThemeRcss(const ResolvedThemeTokens &t,
                                const std::string &override_rcss,
                                bool enable_textures)
{
    // Both Blendo titles use black fields behind their menus.
    const bool tfol = t.resolved_key == "tfol";
    const bool blendo = tfol || t.resolved_key == "gravitybone";
    if (blendo) enable_textures = false;
    const ThemeRgb kDeep{ 7, 9, 13 };
    const ThemeRgb backdrop_rgb = MixRgb(kDeep, t.bg_bot, 0.72f);
    const ThemeRgb scrim_top_rgb = MixRgb(backdrop_rgb, t.bg_top, 0.40f);
    const ThemeRgb surface_elev = MixRgb(t.surface, t.bg_top, 0.42f);
    const ThemeRgb surface_row  = MixRgb(kDeep, t.surface, 0.85f);
    const ThemeRgb surface_hov  = MixRgb(surface_elev, t.accent, 0.24f);
    const ThemeRgb surface_inp  = MixRgb(kDeep, t.bg_bot, 0.55f);
    const ThemeRgb surface_mod  = MixRgb(kDeep, t.surface, 0.94f);
    const ThemeRgb surface_prm  = MixRgb(kDeep, t.bg_bot, 0.62f);
    const ThemeRgb surface_con  = blendo ? ThemeRgb{0, 0, 0} : MixRgb(kDeep, t.bg_bot, 0.76f);
    const ThemeRgb surface_ctb  = MixRgb(t.surface, t.bg_top, 0.28f);
    const ThemeRgb border_rgb   = MixRgb(ThemeRgb{ 186, 198, 214 }, t.rim, 0.48f);

    /* Ensure readable secondary text tint matching family warmth/coolness */
    const ThemeRgb text_main  = MixRgb(ThemeRgb{ 232, 238, 245 }, t.accent2, 0.06f);
    const ThemeRgb text_muted = EnsureMinContrastOnDark(
        MixRgb(ThemeRgb{ 152, 166, 184 }, t.accent2, 0.10f), t.surface, 4.6);

    const ThemeRgb primary_hover_fill = MixRgb(t.accent_dim, t.accent_bright, 0.40f);
    double hover_ratio = 0.0;
    const ThemeRgb primary_hover_fg = PickBestForeground(primary_hover_fill, hover_ratio);
    const ThemeRgb accent2_text = EnsureMinContrastOnDark(t.accent2, t.surface, 4.6);

    char num[64];
    std::string css;
    css.reserve(5600 + override_rcss.size());

    css += "/* Synthesized fnTech2 theme tokens: profile=" + t.resolved_key +
           " family=" + t.family_key + " pack=" + t.texture_key + " */\n";
    if (enable_textures) {
        const std::string pack = t.texture_key.empty()
            ? (t.family_key.empty() ? std::string("engine") : t.family_key)
            : t.texture_key;
        css += "@spritesheet theme-chrome {\n"
               "    src: \"themetex://" + pack + "/plate\";\n"
               "    resolution: 2x;\n"
               "    plate-outer: 0px 0px 256px 256px;\n"
               "    plate-inner: 42px 42px 172px 172px;\n"
               "}\n\n";
        if (t.has_bar_chrome) {
            css += "@spritesheet theme-bar {\n"
                   "    src: \"themetex://" + pack + "/bar\";\n"
                   "    resolution: 2x;\n"
                   "    bar-outer: 0px 0px 256px 144px;\n"
                   "    bar-inner: 50px 36px 156px 72px;\n"
                   "}\n\n";
        }
    }
    css += "body {\n";
    css += "    --ui-backdrop: " + FormatRgba(backdrop_rgb, 210) + ";\n";
    css += "    --ui-backdrop-opaque: " + FormatHex(backdrop_rgb) + ";\n";
    css += "    --ui-scrim-strong: " + FormatRgba(backdrop_rgb, 234) + ";\n";
    css += "    --ui-scrim-fade: " + FormatRgba(backdrop_rgb, 62) + ";\n";
    css += "    --ui-scrim-top: " + FormatRgba(scrim_top_rgb, 204) + ";\n";
    css += "    --ui-scrim-bot: " + FormatRgba(backdrop_rgb, 224) + ";\n";
    css += "    --ui-scrim-ingame-top: " + FormatRgba(scrim_top_rgb, blendo ? 208 : 136) + ";\n";
    css += "    --ui-scrim-ingame-bot: " + FormatRgba(backdrop_rgb, blendo ? 212 : 174) + ";\n";
    css += "    --ui-scrim-tex-top: " + FormatRgba(scrim_top_rgb, 114) + ";\n";
    css += "    --ui-scrim-tex-bot: " + FormatRgba(backdrop_rgb, 152) + ";\n";
    css += "    --ui-con-tint-top: " + FormatRgba(backdrop_rgb, 78) + ";\n";
    css += "    --ui-con-tint-bot: " + FormatRgba(backdrop_rgb, 122) + ";\n";
    css += "    --ui-surface: " + FormatRgba(t.surface, 222) + ";\n";
    css += "    --ui-surface-glass: " + FormatRgba(t.surface, 192) + ";\n";
    css += "    --ui-surface-elevated: " + FormatRgba(surface_elev, 216) + ";\n";
    css += "    --ui-surface-row: " + FormatRgba(surface_row, 206) + ";\n";
    css += "    --ui-surface-hover: " + FormatRgba(surface_hov, 238) + ";\n";
    css += "    --ui-surface-input: " + FormatRgba(surface_inp, 236) + ";\n";
    css += "    --ui-surface-modal: " + FormatHex(surface_mod) + ";\n";
    css += "    --ui-surface-prompt: " + FormatRgba(surface_prm, 228) + ";\n";
    css += "    --ui-surface-hud: " + FormatRgba(backdrop_rgb, 182) + ";\n";
    css += "    --ui-surface-con: " + FormatRgba(surface_con, tfol ? 128 : blendo ? 160 : 242) + ";\n";
    css += "    --ui-surface-con-opaque: " + FormatHex(surface_con) + ";\n";
    css += "    --ui-surface-con-title: " + FormatRgba(surface_ctb, 236) + ";\n";
    css += "    --ui-surface-osk: " + FormatRgba(surface_con, 248) + ";\n";
    css += "    --ui-nav-sweep: " + FormatRgba(t.accent, 54) + ";\n";
    css += "    --ui-nav-sweep-pri: " + FormatRgba(t.accent, 88) + ";\n";
    css += "    --ui-nav-sweep-end: rgba(0, 0, 0, 0);\n";

    css += "    --ui-border: " + FormatRgba(border_rgb, 56) + ";\n";
    css += "    --ui-border-subtle: " + FormatRgba(border_rgb, 34) + ";\n";
    css += "    --ui-border-strong: " + FormatRgba(border_rgb, 110) + ";\n";

    css += "    --ui-accent: " + FormatHex(t.accent) + ";\n";
    css += "    --ui-accent-bright: " + FormatHex(t.accent_bright) + ";\n";
    css += "    --ui-accent-dim: " + FormatHex(t.accent_dim) + ";\n";
    css += "    --ui-accent-hover: " + FormatHex(primary_hover_fill) + ";\n";
    css += "    --ui-accent-fg: " + FormatHex(t.accent_fg) + ";\n";
    css += "    --ui-accent-hover-fg: " + FormatHex(primary_hover_fg) + ";\n";
    css += "    --ui-accent-text: " + FormatHex(t.accent_text) + ";\n";
    css += "    --ui-accent-soft: " + FormatRgba(t.accent, 42) + ";\n";
    css += "    --ui-accent-mid: " + FormatRgba(t.accent, 74) + ";\n";
    css += "    --ui-accent-line: " + FormatRgba(t.accent, 152) + ";\n";
    css += "    --ui-accent2: " + FormatHex(accent2_text) + ";\n";
    css += "    --ui-accent2-soft: " + FormatRgba(t.accent2, 48) + ";\n";
    css += "    --ui-glow: " + FormatRgba(t.accent, t.glow_alpha) + ";\n";
    css += "    --ui-glow-none: rgba(0, 0, 0, 0);\n";

    css += "    --ui-text: " + FormatHex(text_main) + ";\n";
    css += "    --ui-text-bright: #f8fafc;\n";
    css += "    --ui-text-muted: " + FormatHex(text_muted) + ";\n";

    std::snprintf(num, sizeof(num), "%.1fdp", t.radius_card_dp);
    css += "    --ui-radius-card: " + std::string(num) + ";\n";
    std::snprintf(num, sizeof(num), "%.1fdp", t.radius_btn_dp);
    css += "    --ui-radius-btn: " + std::string(num) + ";\n";
    std::snprintf(num, sizeof(num), "%.1fdp", t.radius_row_dp);
    css += "    --ui-radius-row: " + std::string(num) + ";\n";
    std::snprintf(num, sizeof(num), "%.1fdp", t.radius_chip_dp);
    css += "    --ui-radius-chip: " + std::string(num) + ";\n";
    std::snprintf(num, sizeof(num), "%.1fdp", t.border_w_dp);
    css += "    --ui-border-w: " + std::string(num) + ";\n";
    std::snprintf(num, sizeof(num), "%.1fdp", t.hero_border_w_dp);
    css += "    --ui-hero-border-w: " + std::string(num) + ";\n";
    std::snprintf(num, sizeof(num), "%.1fdp", t.title_tracking_dp);
    css += "    --ui-title-tracking: " + std::string(num) + ";\n";
    css += "}\n";

    if (enable_textures) {
        const std::string pack = t.texture_key.empty()
            ? (t.family_key.empty() ? std::string("engine") : t.family_key)
            : t.texture_key;
        css += "\n/* Bespoke forged-metal / console bulkhead chrome for pack=" + pack + " */\n"
               ".backdrop-scrim {\n"
               "    decorator: vertical-gradient(var(--ui-scrim-tex-top) var(--ui-scrim-tex-bot)),\n"
               "               image(\"themetex://" + pack + "/conback\" cover);\n"
               "    image-color: rgba(255, 255, 255, 226);\n"
               "}\n"
               ".backdrop-scrim.title-backdrop {\n"
               "    decorator: horizontal-gradient(var(--ui-scrim-strong) var(--ui-scrim-fade));\n"
               "}\n"
               ".backdrop-scrim.title-backdrop-idle {\n"
               "    decorator: horizontal-gradient(var(--ui-scrim-strong) var(--ui-scrim-tex-bot)),\n"
               "               image(\"themetex://" + pack + "/conback\" cover);\n"
               "    image-color: rgba(240, 240, 240, 214);\n"
               "}\n"
               ".backdrop-scrim.player-backdrop {\n"
               "    decorator: horizontal-gradient(var(--ui-scrim-strong) var(--ui-nav-sweep-end));\n"
               "}\n"
               ".backdrop-scrim.in-game-backdrop {\n"
               "    decorator: vertical-gradient(var(--ui-scrim-ingame-top) var(--ui-scrim-ingame-bot));\n"
               "}\n"
               ".card, .card-hero, .title-plinth, .levelshot-card {\n"
               "    decorator: ninepatch(plate-outer, plate-inner, 14dp 14dp 14dp 14dp);\n"
               "    image-color: rgba(244, 244, 244, 238);\n"
               "    border-left: 0dp transparent;\n"
               "    padding: 16dp 20dp;\n"
               "}\n"
               ".card-compact {\n"
               "    decorator: ninepatch(plate-outer, plate-inner, 11dp 11dp 11dp 11dp);\n"
               "    padding: 13dp 16dp;\n"
               "}\n"
               ".card-hero, .title-plinth {\n"
               "    image-color: rgba(255, 255, 255, 242);\n"
               "}\n"
               ".modal-box {\n"
               "    background-color: transparent;\n"
               "    border: 0dp transparent;\n"
               "    padding: 24dp 26dp;\n"
               "    decorator: ninepatch(plate-outer, plate-inner, 16dp 16dp 16dp 16dp);\n"
               "    image-color: #ffffff;\n"
               "}\n"
               ".con-bg {\n"
               "    background-color: transparent;\n"
               "    decorator: vertical-gradient(var(--ui-con-tint-top) var(--ui-con-tint-bot)),\n"
               "               image(\"themetex://" + pack + "/conback\" cover);\n"
               "    image-color: #ffffff;\n"
               "}\n";
        if (t.has_bar_chrome) {
            css += ".con-titlebar {\n"
                   "    background-color: transparent;\n"
                   "    decorator: vertical-gradient(var(--ui-con-tint-top) var(--ui-con-tint-bot)),\n"
                   "               ninepatch(bar-outer, bar-inner, 6dp 16dp 6dp 16dp);\n"
                   "    image-color: rgba(248, 248, 248, 242);\n"
                   "    border-bottom: 1dp var(--ui-border-strong);\n"
                   "}\n"
                   ".online-banner-bar {\n"
                   "    background-color: transparent;\n"
                   "    decorator: vertical-gradient(var(--ui-con-tint-top) var(--ui-con-tint-bot)),\n"
                   "               ninepatch(bar-outer, bar-inner, 7dp 16dp 7dp 16dp);\n"
                   "    image-color: rgba(246, 246, 246, 236);\n"
                   "    padding: 10dp 18dp;\n"
                   "}\n";
        } else {
            css += ".con-titlebar {\n"
                   "    background-color: rgba(0, 0, 0, 108);\n"
                   "    border-bottom: 1dp var(--ui-border);\n"
                   "}\n";
        }
        css += ".con-comp-card {\n"
               "    background-color: transparent;\n"
               "    border: 0dp transparent;\n"
               "    padding: 6dp;\n"
               "    decorator: ninepatch(plate-outer, plate-inner, 12dp 12dp 12dp 12dp);\n"
               "    image-color: #ffffff;\n"
               "}\n"
               ".osk-panel {\n"
               "    background-color: transparent;\n"
               "    border: 0dp transparent;\n"
               "    decorator: ninepatch(plate-outer, plate-inner, 12dp 12dp 12dp 12dp);\n"
               "    image-color: #ffffff;\n"
               "}\n"
               ".hud-root.hud-bg-themed .hud-stat {\n"
               "    decorator: ninepatch(plate-outer, plate-inner, 10dp 10dp 10dp 10dp);\n"
               "    image-color: rgba(244, 244, 244, 214);\n"
               "}\n"
               ".hud-root.hud-bg-themed .hud-stat.hud-tone-health-low {\n"
               "    image-color: rgba(255, 132, 132, 236);\n"
               "}\n"
               ".hud-root.hud-bg-themed.hud-mode-competitive .hud-stat,\n"
               ".hud-root.hud-bg-themed.hud-mode-minimal .hud-stat {\n"
               "    decorator: none;\n"
               "}\n";
    }

    if (blendo) {
        // Retail uses a black conback, outlined white type and an orange rule.
        // Keep the retained completion popup, keyboard button and log metrics.
        css += ".con-titlebar { background-color: rgba(0, 0, 0, 94); border-bottom: 0dp; }\n"
               ".con-title-marker { display: none; }\n"
               "#con-profile-pill { border: 0dp; background-color: transparent; font-size: 12dp; letter-spacing: 1dp; }\n"
               ".con-version { color: #a2d294; }\n"
               ".con-log-row { color: #ffffff; }\n"
               ".con-log-row .con-seg { font-size: 15dp; font-effect: shadow(1dp 1dp #000000); }\n"
               ".con-edit-trough { border: 0dp; padding: 0dp; background-color: transparent; }\n"
               ".con-prompt-chevron { color: #ffffff; }\n"
               ".con-edit-caret { background-color: #ffffff; }\n"
               ".con-foot-rail { height: 4dp; background-color: #ff8a00; }\n"
               "@media (theme: high-contrast) {\n"
               "    .con-version { color: #ffffff; }\n"
               "    .con-edit-trough { border: 1dp #ffffff; }\n"
               "    .con-foot-rail { background-color: var(--ui-accent); }\n"
               "}\n";
    }

    if (tfol) {
        css += ".con-version { color: #ff9a28; }\n"
               ".con-foot-rail { height: 2dp; }\n";
    }

    if (!override_rcss.empty()) {
        css += "\n/* Sandboxed user/mod ui/theme_override.rcss */\n";
        css += override_rcss;
        css += "\n";
    }

    /* Native RmlUi 6.3 @media (theme: ...) accessibility overrides (always highest precedence) */
    css += "\n@media (theme: opaque-backing) {\n"
           "    body {\n"
           "        --ui-backdrop: " + FormatHex(backdrop_rgb) + ";\n"
           "        --ui-scrim-strong: " + FormatHex(backdrop_rgb) + ";\n"
           "        --ui-scrim-fade: " + FormatHex(backdrop_rgb) + ";\n"
           "        --ui-scrim-top: " + FormatHex(scrim_top_rgb) + ";\n"
           "        --ui-scrim-bot: " + FormatHex(backdrop_rgb) + ";\n"
           "        --ui-scrim-ingame-top: " + FormatHex(scrim_top_rgb) + ";\n"
           "        --ui-scrim-ingame-bot: " + FormatHex(backdrop_rgb) + ";\n"
           "        --ui-scrim-tex-top: " + FormatRgba(scrim_top_rgb, 145) + ";\n"
           "        --ui-scrim-tex-bot: " + FormatRgba(backdrop_rgb, 185) + ";\n"
           "        --ui-surface-glass: " + FormatHex(t.surface) + ";\n"
           "        --ui-surface-con: " + FormatHex(surface_con) + ";\n"
           "    }\n"
           "    .backdrop-scrim, .card, .card-hero, .title-plinth, .levelshot-card {\n"
           "        image-color: #ffffff;\n"
           "    }\n"
           "}\n";

    css += "\n@media (theme: high-contrast) {\n"
           "    body {\n"
           "        --ui-backdrop: #000000;\n"
           "        --ui-backdrop-opaque: #000000;\n"
           "        --ui-scrim-strong: #000000;\n"
           "        --ui-scrim-fade: #000000;\n"
           "        --ui-scrim-top: #000000;\n"
           "        --ui-scrim-bot: #000000;\n"
           "        --ui-scrim-ingame-top: #000000;\n"
           "        --ui-scrim-ingame-bot: #000000;\n"
           "        --ui-scrim-tex-top: #000000;\n"
           "        --ui-scrim-tex-bot: #000000;\n"
           "        --ui-con-tint-top: #000000;\n"
           "        --ui-con-tint-bot: #000000;\n"
           "        --ui-surface: #0b0b0b;\n"
           "        --ui-surface-glass: #0b0b0b;\n"
           "        --ui-surface-elevated: #141414;\n"
           "        --ui-surface-row: #0f0f0f;\n"
           "        --ui-surface-hover: #222222;\n"
           "        --ui-surface-input: #000000;\n"
           "        --ui-surface-modal: #000000;\n"
           "        --ui-surface-prompt: #000000;\n"
           "        --ui-surface-hud: #000000;\n"
           "        --ui-surface-con: #000000;\n"
           "        --ui-surface-con-opaque: #000000;\n"
           "        --ui-surface-con-title: #0d0d0d;\n"
           "        --ui-surface-osk: #000000;\n"
           "        --ui-nav-sweep: rgba(253, 224, 71, 68);\n"
           "        --ui-nav-sweep-pri: rgba(253, 224, 71, 96);\n"
           "        --ui-nav-sweep-end: #000000;\n"
           "        --ui-border: #ffffff;\n"
           "        --ui-border-subtle: #d4d4d4;\n"
           "        --ui-border-strong: #ffffff;\n"
           "        --ui-accent: #fde047;\n"
           "        --ui-accent-bright: #fef08a;\n"
           "        --ui-accent-dim: #fde047;\n"
           "        --ui-accent-hover: #fef08a;\n"
           "        --ui-accent-fg: #000000;\n"
           "        --ui-accent-hover-fg: #000000;\n"
           "        --ui-accent-text: #fde047;\n"
           "        --ui-accent-soft: rgba(253, 224, 71, 64);\n"
           "        --ui-accent-mid: rgba(253, 224, 71, 96);\n"
           "        --ui-accent-line: #fde047;\n"
           "        --ui-accent2: #7dd3fc;\n"
           "        --ui-glow: rgba(0, 0, 0, 0);\n"
           "        --ui-text: #ffffff;\n"
           "        --ui-text-bright: #ffffff;\n"
           "        --ui-text-muted: #e5e7eb;\n"
           "        --ui-border-w: 2dp;\n"
           "    }\n"
           "    .backdrop-scrim, .backdrop-scrim.title-backdrop, .backdrop-scrim.title-backdrop-idle, .backdrop-scrim.player-backdrop, .backdrop-scrim.in-game-backdrop, .con-bg {\n"
           "        decorator: none;\n"
           "        background-color: #000000;\n"
           "    }\n"
           "    .con-titlebar, .online-banner-bar {\n"
           "        decorator: none;\n"
           "        background-color: #0d0d0d;\n"
           "        border: 2dp #ffffff;\n"
           "    }\n"
           "    .card, .card-hero, .title-plinth, .levelshot-card, .modal-box, .con-comp-card, .osk-panel, .hud-root.hud-bg-themed .hud-stat {\n"
           "        decorator: none;\n"
           "        background-color: #0b0b0b;\n"
           "        border: 2dp #ffffff;\n"
           "    }\n"
           "}\n";

    css += "\n@media (theme: reduced-motion) {\n"
           "    body {\n"
           "        --ui-glow: rgba(0, 0, 0, 0);\n"
           "    }\n"
           "    .menu-item, .tab-btn, .btn, .nav-btn, .subcat-chip, .flag-chip, .preset-card, .setting-row, .table-row {\n"
           "        transition: none;\n"
           "    }\n"
           "    .menu-item:hover, .menu-item:focus, .menu-item:active,\n"
           "    .tab-btn:hover, .tab-btn:focus,\n"
           "    .btn:active, .subcat-chip:active, .flag-chip:active,\n"
           "    .preset-card:hover, .preset-card:focus {\n"
           "        transform: none;\n"
           "    }\n"
           "}\n";

    return css;
}

std::vector<std::pair<std::string, std::string>> BuildThemeSettingChoices(
    const std::string &current_value)
{
    std::vector<std::pair<std::string, std::string>> choices = {
        { "auto",         "Auto (Active Game)" },
        { "q1",           "Quake (Forged Bronze)" },
        { "q1re",         "Quake Rerelease (Slate Bronze)" },
        { "qw",           "QuakeWorld (Arena Steel)" },
        { "q2",           "Quake II (Stroggos Iron)" },
        { "q2re",         "Quake II Rerelease (Remaster Steel)" },
        { "engine",       "fnTech2 Engine" },
        { "industrial",   "Industrial (Generic)" },
        { "gothic",       "Gothic (Hexen / Heretic)" },
        { "noir_cyber",   "Noir / Cyber (Anachronox)" },
        { "tactical",     "Tactical (UFO / SoF)" },
        { "arcade_indie", "Arcade / Indie (Paintball)" },
    };

    const std::string cur = LowerTrim(current_value);
    if (!cur.empty()) {
        bool found = false;
        for (const auto &ch : choices) {
            if (ch.first == cur) {
                found = true;
                break;
            }
        }
        if (!found) {
            const fntech2_theme_palette_t *pal = Com_GameTheme_PaletteByKey(cur.c_str());
            if (pal && pal->id != FNTECH2_PROFILE_INVALID && pal->key) {
                choices.emplace_back(pal->key, std::string("Profile: ") + pal->key);
            }
        }
    }
    return choices;
}

} // namespace fntech2::ui
