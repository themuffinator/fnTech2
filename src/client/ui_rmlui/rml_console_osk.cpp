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

#include "rml_console_osk.hpp"
#include "rml_interfaces.hpp"
#include "rml_settings_catalog.hpp"
#include "rml_theme.hpp"

#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Input.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace fntech2::ui {

namespace {

constexpr uint32_t kDefaultConsoleRgb = 0xE6EEF5u;
constexpr uint32_t kTimestampRgb = 0x94A3B8u;
constexpr uint32_t kAltColorRgb = 0x6EE7B7u;

uint32_t ColorIndexToRgb(uint8_t idx)
{
    switch (idx) {
    case 0: return 0x7B8794u; /* black -> legible dark grey on dark surface */
    case 1: return 0xF87171u; /* red */
    case 2: return 0x4ADE80u; /* green */
    case 3: return 0xFACC15u; /* yellow */
    case 4: return 0x60A5FAu; /* blue */
    case 5: return 0x22D3EEu; /* cyan */
    case 6: return 0xE879F9u; /* magenta */
    case 7: return kDefaultConsoleRgb; /* white */
    case 8: return kAltColorRgb;       /* COLOR_INDEX_ALT */
    default: return kDefaultConsoleRgb;
    }
}

uint32_t CaretDigitToRgb(char digit)
{
    switch (digit) {
    case '0': return 0x7B8794u;
    case '1': return 0xF87171u;
    case '2': return 0x4ADE80u;
    case '3': return 0xFACC15u;
    case '4': return 0x60A5FAu;
    case '5': return 0x22D3EEu;
    case '6': return 0xE879F9u;
    case '7': return kDefaultConsoleRgb;
    case '8': return 0xFB923Cu;
    case '9': return 0x94A3B8u;
    default:  return kDefaultConsoleRgb;
    }
}

std::string RgbToHex(uint32_t rgb)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%06x", rgb & 0xFFFFFFu);
    return std::string(buf);
}

void SetElementPlainText(Rml::Element *el, const std::string &text)
{
    if (!el) return;
    if (el->GetNumChildren() == 1) {
        if (auto *tn = dynamic_cast<Rml::ElementText *>(el->GetFirstChild())) {
            tn->SetText(text);
            return;
        }
    }
    while (Rml::Element *child = el->GetFirstChild()) {
        el->RemoveChild(child);
    }
    if (Rml::ElementDocument *doc = el->GetOwnerDocument()) {
        if (auto node = doc->CreateTextNode(text)) {
            el->AppendChild(std::move(node));
        }
    }
}

void SetElementPlainText(Rml::Element *el, const char *text)
{
    SetElementPlainText(el, text ? std::string(text) : std::string());
}

std::string FormatCvarFlags(uint32_t flags)
{
    /* Matches inc/shared/shared.h & inc/common/cvar.h bit positions */
    struct FlagDesc { uint32_t bit; const char *name; };
    static const FlagDesc kFlags[] = {
        { 1u << 0,  "ARCHIVE" },
        { 1u << 1,  "USERINFO" },
        { 1u << 2,  "SERVERINFO" },
        { 1u << 3,  "NOSET" },
        { 1u << 4,  "LATCH" },
        { 1u << 5,  "CHEAT" },
        { 1u << 6,  "PRIVATE" },
        { 1u << 7,  "ROM" },
        { 1u << 14, "VID_RESTART" },
        { 1u << 15, "SND_RESTART" },
    };
    std::string out;
    for (const auto &f : kFlags) {
        if (flags & f.bit) {
            if (!out.empty()) out += " | ";
            out += f.name;
        }
    }
    return out;
}

bool PointInElement(Rml::Element *el, int x, int y)
{
    if (!el || !el->IsVisible()) return false;
    Rml::Vector2f pos = el->GetAbsoluteOffset(Rml::BoxArea::Border);
    Rml::Vector2f sz = el->GetBox().GetSize(Rml::BoxArea::Border);
    if (sz.x <= 0.0f || sz.y <= 0.0f) return false;
    float fx = static_cast<float>(x);
    float fy = static_cast<float>(y);
    return fx >= pos.x && fx <= (pos.x + sz.x) &&
           fy >= pos.y && fy <= (pos.y + sz.y);
}

// Pointer artwork is specified in logical pixels relative to the hotspot.
// Negative distances are inside the contour. The nearest edge gives us a
// smooth one-pixel transition even when the renderer has MSAA turned off.
template<size_t N>
float ContourDistance(Rml::Vector2f p, const Rml::Vector2f (&points)[N])
{
    float nearest = 1e6f;
    bool inside = false;
    auto a = points[N - 1];
    for (const auto b : points) {
        const auto edge = b - a;
        const auto delta = p - a;
        const float t = std::clamp(delta.DotProduct(edge) / edge.SquaredMagnitude(), 0.0f, 1.0f);
        nearest = std::min(nearest, (delta - edge * t).SquaredMagnitude());
        if ((a.y > p.y) != (b.y > p.y) && delta.x < delta.y * edge.x / edge.y)
            inside = !inside;
        a = b;
    }
    return inside ? -std::sqrt(nearest) : std::sqrt(nearest);
}

struct PointerSprite {
    uint32_t geometry = 0;
    uint32_t texture = 0;

    void Release(const HostCallbacks &host)
    {
        if (geometry) host.release_geometry(geometry);
        if (texture) host.release_texture(texture);
        geometry = texture = 0;
    }

    bool Build(const HostCallbacks &host, bool text, float scale, bool contrast, const ResolvedThemeTokens &theme)
    {
        // Rasterize once at the drawable's actual density. Integer quad bounds
        // keep the tip and the I-beam centre aligned with the event coordinates.
        const int ox = static_cast<int>(std::ceil((text ? 9 : 4) * scale));
        const int oy = static_cast<int>(std::ceil((text ? 15 : 4) * scale));
        const int w = text ? 2 * ox : ox + static_cast<int>(std::ceil(24 * scale));
        const int h = text ? 2 * oy : oy + static_cast<int>(std::ceil(31 * scale));
        const float l = -float(ox), r = float(w - ox), t = -float(oy), b = float(h - oy);
        const Vertex2D verts[] = {
            {{l, t}, {0, 0}, 0xffffffffu}, {{r, t}, {1, 0}, 0xffffffffu},
            {{r, b}, {1, 1}, 0xffffffffu}, {{l, b}, {0, 1}, 0xffffffffu}
        };
        constexpr uint32_t indices[] = {0, 1, 2, 0, 2, 3};
        geometry = host.compile_geometry(verts, 4, indices, 6);
        if (!geometry) return false;

        static const Rml::Vector2f arrow[] = {
            {0, 0}, {19, 14}, {10.8f, 14.8f}, {15, 21.7f}, {11.3f, 24.3f}, {6.9f, 17.2f}, {2, 22}
        };
        static const Rml::Vector2f inset[] = {{3, 5}, {14.4f, 12.6f}, {9, 13.1f}, {3.7f, 18}};
        // Reflect one flared terminal across both axes to keep the stem centred.
        static const Rml::Vector2f beam[] = {
            {-2, -2}, {0.75f, -2}, {0.75f, 6.3f}, {2, 7.5f}, {4.4f, 7.5f},
            {4.4f, 9}, {1.5f, 9}, {0, 8}, {-2, 8}
        };
        auto distance = [&](Rml::Vector2f p) {
            return text ? ContourDistance({std::abs(p.x), std::abs(p.y)}, beam) : ContourDistance(p, arrow);
        };
        auto coverage = [scale](float d) { return std::clamp(0.5f - d * scale, 0.0f, 1.0f); };
        auto rgb = [](ThemeRgb c) { return Rml::Colourf(c.r / 255.f, c.g / 255.f, c.b / 255.f, 1); };
        const Rml::Colourf white(1, 1), ink(0.022f, 0.032f, 0.05f, 1);
        const auto accent = rgb(theme.accent);
        const auto highlight = rgb(theme.accent_bright);
        const float outline = contrast ? 2.1f : (text ? 1.05f : 1.55f);
        std::vector<uint8_t> pixels(w * h * 4);
        auto *out = pixels.data();
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const Rml::Vector2f p((x + 0.5f - ox) / scale, (y + 0.5f - oy) / scale);
                const float d = distance(p);
                const float shadow = distance(p - Rml::Vector2f(0, 1.4f)) - outline;
                Rml::Colourf pixel(0, contrast ? 0.f : 0.5f * std::clamp(0.5f - shadow / 3.6f, 0.f, 1.f));
                // Composite directly in the premultiplied format used by the UI bridge.
                auto paint = [&](Rml::Colourf color, float opacity) { pixel += (color - pixel) * opacity; };
                paint(ink, coverage(d - outline));
                if (text) {
                    const float cap = coverage(6.8f - std::abs(p.y));
                    paint(contrast ? white : white + (highlight - white) * cap, coverage(d - (contrast ? 0.25f : 0.f)));
                } else {
                    const float shade = contrast ? 0.f : coverage(0.63f * p.y - p.x) * std::clamp(p.y / 25.f, 0.f, 1.f);
                    paint(white - Rml::Colourf(0.27f, 0.22f, 0.16f, 0) * shade, coverage(d - 0.3f));
                    const float core = ContourDistance(p, inset);
                    paint(ink, coverage(core - 0.35f));
                    const float top = std::clamp((15.f - p.y) / 9.f, 0.f, 1.f);
                    paint(contrast ? white : accent + (highlight - accent) * top, coverage(core + 0.85f));
                }
                for (float channel : {pixel.red, pixel.green, pixel.blue, pixel.alpha})
                    *out++ = static_cast<uint8_t>(std::clamp(channel, 0.f, 1.f) * 255.f + 0.5f);
            }
        }
        texture = host.create_texture(pixels.data(), w, h);
        if (!texture) Release(host);
        return texture != 0;
    }
};

struct WrappedLogLine {
    std::string text;
    int run_starts[kConMaxSegments] = { 0 };
    uint32_t run_rgbs[kConMaxSegments] = { 0 };
    uint8_t run_count = 0;
    uint32_t raw_seq = 0;
};

struct CachedRowDom {
    Rml::Element *row = nullptr;
    Rml::Element *sel = nullptr;
    Rml::Element *segs[kConMaxSegments] = { nullptr };
    std::string seg_text[kConMaxSegments];
    uint32_t seg_rgb[kConMaxSegments] = { 0 };
    bool sel_vis = false;
    int sel_left_px = -1;
    int sel_width_px = -1;
};

struct CachedCompRowDom {
    Rml::Element *row = nullptr;
    Rml::Element *parts[5] = { nullptr };
    Rml::Element *val = nullptr;
    bool visible = false;
    bool selected = false;
    bool hovered = false;
    std::string part_text[5];
    std::string val_text;
    int val_class = 0; /* 0=normal, 1=modified, 2=active, 3=redacted */
};

} // namespace

struct RetainedConsoleOsk::Impl {
    const HostCallbacks &host;
    BeginEndRenderFn begin_render;
    BeginEndRenderFn end_render;
    LookupDescFn lookup_cvar_desc;
    PromptFamilyFn get_prompt_family;

    Rml::Context *menu_ctx = nullptr;
    Rml::Context *con_ctx = nullptr;
    Rml::Context *osk_ctx = nullptr;

    Rml::ElementDocument *con_doc = nullptr;
    Rml::ElementDocument *osk_doc = nullptr;
    bool con_doc_failed = false;
    bool osk_doc_failed = false;

    int width = 1280;
    int height = 720;
    float dp_ratio = 1.0f;

    /* Accessibility / visual cvars */
    bool opaque_backing = false;
    bool high_contrast = false;
    bool reduced_motion = false;
    int osk_mode = 1; /* ui_onScreenKeyboard: 0=never, 1=auto, 2=always */

    /* Cached console DOM pointers */
    Rml::Element *el_con_panel = nullptr;
    Rml::Element *el_con_bg = nullptr;
    Rml::Element *el_con_profile_pill = nullptr;
    Rml::Element *el_con_mode_pill = nullptr;
    Rml::Element *el_con_clock = nullptr;
    Rml::Element *el_con_version = nullptr;
    Rml::Element *el_con_log_vp = nullptr;
    Rml::Element *el_con_log_rows = nullptr;
    Rml::Element *el_con_scroll_pill = nullptr;
    Rml::Element *el_con_sb_track = nullptr;
    Rml::Element *el_con_sb_thumb = nullptr;
    Rml::Element *el_con_status_bar = nullptr;
    Rml::Element *el_con_status_fill = nullptr;
    Rml::Element *el_con_status_text = nullptr;
    Rml::Element *el_con_edit_trough = nullptr;
    Rml::Element *el_con_chevron = nullptr;
    Rml::Element *el_con_edit_field = nullptr;
    Rml::Element *el_con_edit_sel = nullptr;
    Rml::Element *el_con_edit_text = nullptr;
    Rml::Element *el_con_edit_ghost = nullptr;
    Rml::Element *el_con_edit_caret = nullptr;
    Rml::Element *el_con_kb_btn = nullptr;
    Rml::Element *el_con_comp_card = nullptr;
    Rml::Element *el_con_comp_scroll_track = nullptr;
    Rml::Element *el_con_comp_scroll_thumb = nullptr;
    Rml::Element *el_con_comp_footer = nullptr;
    Rml::Element *el_con_comp_meta = nullptr;
    Rml::Element *el_con_comp_count = nullptr;
    Rml::Element *el_con_notify_wrap = nullptr;
    Rml::Element *el_con_notify[kConMaxNotifyRows] = { nullptr };
    Rml::Element *el_con_notify_segs[kConMaxNotifyRows][kConMaxSegments] = { { nullptr } };
    CachedRowDom con_rows[kConMaxRows];
    CachedCompRowDom comp_rows[kConMaxCompletionRows];

    /* Cached OSK DOM pointers */
    Rml::Element *el_osk_panel = nullptr;
    Rml::Element *el_osk_layer_badge = nullptr;
    Rml::Element *el_osk_shift_badge = nullptr;
    Rml::Element *el_osk_target_badge = nullptr;
    Rml::Element *el_osk_hint_back = nullptr;
    Rml::Element *el_osk_close_btn = nullptr;
    Rml::Element *el_osk_keys[kOskCharKeys] = { nullptr };
    Rml::Element *el_osk_key_labels[kOskCharKeys] = { nullptr };
    Rml::Element *el_osk_func[static_cast<int>(OskFuncKey::Count)] = { nullptr };
    Rml::Element *el_osk_con_row = nullptr;
    Rml::Element *el_osk_con[static_cast<int>(OskConsoleKey::Count)] = { nullptr };
    Rml::Element *el_osk_layer_next = nullptr;
    Rml::Element *el_osk_done_label = nullptr;
    Rml::Element *el_osk_b_shift = nullptr;
    Rml::Element *el_osk_b_layer = nullptr;
    Rml::Element *el_osk_b_space = nullptr;
    Rml::Element *el_osk_b_left = nullptr;
    Rml::Element *el_osk_b_right = nullptr;
    Rml::Element *el_osk_b_delete = nullptr;
    Rml::Element *el_osk_b_done = nullptr;
    Rml::Element *el_osk_b_complete = nullptr;
    Rml::Element *el_osk_b_older = nullptr;

    /* Console presentation & interaction state */
    bool con_dirty = true;
    uint32_t con_layout_passes = 0;
    ConsoleStateSnapshot con_state;
    std::vector<WrappedLogLine> wrapped_lines;
    std::vector<ConsoleRawLine> notify_scratch;
    uint32_t last_log_gen = UINT32_MAX;
    uint32_t last_oldest_seq = 0;
    uint32_t last_newest_seq = 0;
    int last_raw_count = 0;
    int last_wrap_cols = -1;
    int last_visible_rows = 16;
    float last_panel_h_dp = -1.0f;
    float last_panel_top_dp = 1e6f;
    int last_panel_alpha_q = -1;
    int last_log_bottom_q = INT32_MIN;
    bool last_panel_vis = false;
    bool last_remote = false;
    std::string last_profile_pill;
    std::string last_clock_str;
    std::string last_version_str;
    std::string last_status_line;
    int last_download_pct = -1;
    std::string last_scroll_pill;
    int last_sb_top_pct = -1;
    int last_sb_size_pct = -1;
    bool last_sb_hovered = false;
    bool last_kb_active = false;
    bool last_kb_hovered = false;
    std::string last_notify_text[kConMaxNotifyRows];
    int last_notify_alpha_q[kConMaxNotifyRows] = { -1, -1, -1, -1 };
    bool last_notify_vis = false;
    struct NotifyInsets {
        int left_dp = 14;
        int top_dp = 10;
        bool suppressed = false;
    } notify, pending_notify;
    int last_notify_left_dp = -1;
    int last_notify_top_dp = -1;
    bool last_comp_sb_vis = false;
    int last_comp_sb_top_q = -1;
    int last_comp_sb_size_q = -1;
    float cached_log_char_adv = 0.0f;
    float cached_edit_char_adv = 0.0f;
    Rml::FontFaceHandle cached_log_font_handle = 0;
    Rml::FontFaceHandle cached_edit_font_handle = 0;
    Rml::FontFaceHandle edit_carets_font_handle = 0;
    std::string cached_arg_context;
    bool cached_strip_quotes = false;
    std::vector<std::string> cached_arg_list;
    std::unordered_map<std::string, const char *> cached_arg_labels;
    std::vector<uint8_t> comp_scratch_mask;
    std::string wrap_scratch_plain;
    std::vector<uint32_t> wrap_scratch_cols;
    bool last_menu_open = false;
    bool osk_menu_force_show = false;

    /* Edit line & caret measurement cache */
    std::string cached_edit_text;
    std::vector<float> edit_carets; /* px from edit text start */
    int edit_scroll_col = 0;
    int last_caret_x_px = -9999;
    int last_caret_w_px = -1;
    bool last_caret_overstrike = false;
    bool last_caret_visible = false;
    std::string last_vis_edit_text;
    std::string last_ghost_text;
    int last_edit_sel_x = -1;
    int last_edit_sel_w = -1;
    bool last_edit_sel_vis = false;
    double now_sec = 0.0;

    /* Completion popup state */
    ConSegmentInfo comp_seg{};
    std::string comp_query_edit;
    int comp_query_cursor = -1;
    std::vector<ConCompletionItem> comp_items;
    int comp_selected = 0;
    int comp_scroll = 0;
    int comp_hovered = -1;
    int comp_visible_rows = 0;
    bool comp_open = false;
    bool comp_cycling = false;
    bool comp_dragging = false;
    bool comp_choice_arg = false;
    bool comp_user_navigated = false;
    bool comp_has_fuzzy = false;
    std::string comp_ghost_suffix;
    bool last_comp_card_vis = false;
    int last_comp_card_x_dp = -9999;
    std::string last_comp_meta;
    std::string last_comp_count;
    bool last_comp_footer_vis = false;

    /* Shared pointer and console selection state */
    int mouse_x = -1;
    int mouse_y = -1;
    PointerSprite arrow, ibeam;
    int preview_x = -1;
    int preview_y = -1;
    bool menu_has_position = false;
    bool sb_hovered = false;
    bool sb_dragging = false;
    bool kb_btn_hovered = false;
    bool edit_dragging = false;
    int edit_drag_anchor = 0;

    /* Log selection in wrapped-line coordinates */
    bool log_sel_active = false;
    bool log_dragging = false;
    bool dragging_log_to_edit = false;
    int log_sel_anchor_line = 0;
    int log_sel_anchor_col = 0;
    int log_sel_end_line = 0;
    int log_sel_end_col = 0;

    /* OSK state */
    bool osk_dirty = true;
    uint32_t osk_layout_passes = 0;
    bool osk_active = false;
    bool osk_serving_console = false;
    bool osk_top = false;
    int osk_layer = static_cast<int>(OskLayer::Latin);
    bool osk_shift = false;
    int osk_console_pref = 0; /* -1=force hide, 0=auto, +1=force show */
    OskFocusCursor osk_focus;
    int osk_hover_row = -1;
    int osk_hover_col = -1;
    bool osk_hover_close = false;
    Rml::Element *osk_menu_el = nullptr;
    Rml::Element *osk_menu_dismissed_el = nullptr;
    std::string osk_menu_initial_val;
    bool last_osk_panel_vis = false;
    bool last_osk_top = false;
    bool last_osk_con_mode = false;
    bool last_osk_shift = false;
    int last_osk_layer = -1;
    int last_osk_focus_r = -1;
    int last_osk_focus_c = -1;
    std::string last_osk_prompt_family;

    Impl(const HostCallbacks &h, BeginEndRenderFn br, BeginEndRenderFn er,
         LookupDescFn ldesc, PromptFamilyFn pfam)
        : host(h), begin_render(std::move(br)), end_render(std::move(er)),
          lookup_cvar_desc(std::move(ldesc)), get_prompt_family(std::move(pfam)) {}

    std::string GetCvar(const char *name, const char *fallback = "") const
    {
        if (!host.get_cvar || !name) return fallback ? fallback : "";
        std::string v = host.get_cvar(name);
        return v.empty() ? std::string(fallback ? fallback : "") : v;
    }

    float SafeDpRatio() const
    {
        return dp_ratio > 0.1f ? dp_ratio : 1.0f;
    }

    static void SetHidden(Rml::Element *el, bool hide)
    {
        if (el) el->SetClass("hidden", hide);
    }

    void RefreshAccessibilityFromCvars()
    {
        opaque_backing = std::atoi(GetCvar("ui_opaque_backing", "0").c_str()) != 0;
        const bool contrast = std::atoi(GetCvar("ui_high_contrast", "0").c_str()) != 0;
        if (high_contrast != contrast) ReleasePointers();
        high_contrast = contrast;
        reduced_motion = std::atoi(GetCvar("ui_reduced_motion", "0").c_str()) != 0;
        osk_mode = std::clamp(std::atoi(GetCvar("ui_onScreenKeyboard", "1").c_str()), 0, 2);

        if (con_ctx) {
            con_ctx->ActivateTheme("opaque-backing", opaque_backing);
            con_ctx->ActivateTheme("high-contrast", high_contrast);
            con_ctx->ActivateTheme("reduced-motion", reduced_motion);
        }
        if (osk_ctx) {
            osk_ctx->ActivateTheme("opaque-backing", opaque_backing);
            osk_ctx->ActivateTheme("high-contrast", high_contrast);
            osk_ctx->ActivateTheme("reduced-motion", reduced_motion);
        }

        if (el_con_panel) {
            el_con_panel->SetClass("opaque-backing", opaque_backing);
            el_con_panel->SetClass("high-contrast", high_contrast);
            con_dirty = true;
        }
        if (el_osk_panel) {
            el_osk_panel->SetClass("high-contrast", high_contrast);
            osk_dirty = true;
        }
    }

    bool EnsureConsoleDoc()
    {
        if (con_doc) return true;
        if (con_doc_failed || !con_ctx) return false;

        con_doc = con_ctx->LoadDocument("ui/console.rml");
        if (!con_doc) {
            con_doc_failed = true;
            if (host.log) {
                host.log(1, "RmlUi: failed to load 'ui/console.rml', falling back to classic console.");
            }
            return false;
        }

        el_con_panel = con_doc->GetElementById("con-panel");
        el_con_bg = con_doc->GetElementById("con-bg");
        el_con_profile_pill = con_doc->GetElementById("con-profile-pill");
        el_con_mode_pill = con_doc->GetElementById("con-mode-pill");
        el_con_clock = con_doc->GetElementById("con-clock");
        el_con_version = con_doc->GetElementById("con-version");
        el_con_log_vp = con_doc->GetElementById("con-log-viewport");
        el_con_log_rows = con_doc->GetElementById("con-log-rows");
        el_con_scroll_pill = con_doc->GetElementById("con-scroll-pill");
        el_con_sb_track = con_doc->GetElementById("con-scrollbar-track");
        el_con_sb_thumb = con_doc->GetElementById("con-scrollbar-thumb");
        el_con_status_bar = con_doc->GetElementById("con-status-bar");
        el_con_status_fill = con_doc->GetElementById("con-status-fill");
        el_con_status_text = con_doc->GetElementById("con-status-text");
        el_con_edit_trough = con_doc->GetElementById("con-edit-trough");
        el_con_chevron = con_doc->GetElementById("con-prompt-chevron");
        el_con_edit_field = con_doc->GetElementById("con-edit-field");
        el_con_edit_sel = con_doc->GetElementById("con-edit-sel");
        el_con_edit_text = con_doc->GetElementById("con-edit-text");
        el_con_edit_ghost = con_doc->GetElementById("con-edit-ghost");
        el_con_edit_caret = con_doc->GetElementById("con-edit-caret");
        el_con_kb_btn = con_doc->GetElementById("con-kb-btn");
        el_con_comp_card = con_doc->GetElementById("con-comp-card");
        el_con_comp_scroll_track = con_doc->GetElementById("con-comp-scroll-track");
        el_con_comp_scroll_thumb = con_doc->GetElementById("con-comp-scroll-thumb");
        el_con_comp_footer = con_doc->GetElementById("con-comp-footer");
        el_con_comp_meta = con_doc->GetElementById("con-comp-meta");
        el_con_comp_count = con_doc->GetElementById("con-comp-count");
        el_con_notify_wrap = con_doc->GetElementById("con-notify-wrap");

        char idbuf[32];
        for (int i = 0; i < kConMaxNotifyRows; ++i) {
            std::snprintf(idbuf, sizeof(idbuf), "con-notify-%d", i);
            el_con_notify[i] = con_doc->GetElementById(idbuf);
            for (int s = 0; s < kConMaxSegments; ++s) {
                std::snprintf(idbuf, sizeof(idbuf), "con-n%ds%d", i, s);
                el_con_notify_segs[i][s] = con_doc->GetElementById(idbuf);
            }
        }
        for (int i = 0; i < kConMaxRows; ++i) {
            std::snprintf(idbuf, sizeof(idbuf), "con-row-%d", i);
            con_rows[i].row = con_doc->GetElementById(idbuf);
            std::snprintf(idbuf, sizeof(idbuf), "con-sel-%d", i);
            con_rows[i].sel = con_doc->GetElementById(idbuf);
            for (int s = 0; s < kConMaxSegments; ++s) {
                std::snprintf(idbuf, sizeof(idbuf), "con-r%ds%d", i, s);
                con_rows[i].segs[s] = con_doc->GetElementById(idbuf);
            }
        }
        for (int i = 0; i < kConMaxCompletionRows; ++i) {
            std::snprintf(idbuf, sizeof(idbuf), "con-comp-row-%d", i);
            comp_rows[i].row = con_doc->GetElementById(idbuf);
            for (int p = 0; p < 5; ++p) {
                std::snprintf(idbuf, sizeof(idbuf), "con-cm%dp%d", i, p);
                comp_rows[i].parts[p] = con_doc->GetElementById(idbuf);
            }
            std::snprintf(idbuf, sizeof(idbuf), "con-cv%d", i);
            comp_rows[i].val = con_doc->GetElementById(idbuf);
        }

        con_doc->Show();
        RefreshAccessibilityFromCvars();
        con_ctx->Update();
        con_dirty = true;
        return true;
    }

    bool EnsureOskDoc()
    {
        if (osk_doc) return true;
        if (osk_doc_failed || !osk_ctx) return false;

        osk_doc = osk_ctx->LoadDocument("ui/keyboard.rml");
        if (!osk_doc) {
            osk_doc_failed = true;
            if (host.log) {
                host.log(1, "RmlUi: failed to load 'ui/keyboard.rml', on-screen keyboard disabled.");
            }
            return false;
        }

        el_osk_panel = osk_doc->GetElementById("osk-panel");
        el_osk_layer_badge = osk_doc->GetElementById("osk-layer-badge");
        el_osk_shift_badge = osk_doc->GetElementById("osk-shift-badge");
        el_osk_target_badge = osk_doc->GetElementById("osk-target-badge");
        el_osk_hint_back = osk_doc->GetElementById("osk-hint-back");
        el_osk_close_btn = osk_doc->GetElementById("osk-close-btn");

        char idbuf[32];
        for (int i = 0; i < kOskCharKeys; ++i) {
            std::snprintf(idbuf, sizeof(idbuf), "osk-key-%d", i);
            el_osk_keys[i] = osk_doc->GetElementById(idbuf);
            std::snprintf(idbuf, sizeof(idbuf), "osk-kl-%d", i);
            el_osk_key_labels[i] = osk_doc->GetElementById(idbuf);
        }

        static const char *const kFuncIds[7] = {
            "osk-shift", "osk-layer", "osk-space", "osk-left",
            "osk-right", "osk-delete", "osk-done"
        };
        for (int i = 0; i < 7; ++i) {
            el_osk_func[i] = osk_doc->GetElementById(kFuncIds[i]);
        }

        el_osk_con_row = osk_doc->GetElementById("osk-console-row");
        static const char *const kConIds[5] = {
            "osk-complete", "osk-older", "osk-newer", "osk-pgup", "osk-pgdn"
        };
        for (int i = 0; i < 5; ++i) {
            el_osk_con[i] = osk_doc->GetElementById(kConIds[i]);
        }

        el_osk_layer_next = osk_doc->GetElementById("osk-layer-next");
        el_osk_done_label = osk_doc->GetElementById("osk-done-label");
        el_osk_b_shift = osk_doc->GetElementById("osk-b-shift");
        el_osk_b_layer = osk_doc->GetElementById("osk-b-layer");
        el_osk_b_space = osk_doc->GetElementById("osk-b-space");
        el_osk_b_left = osk_doc->GetElementById("osk-b-left");
        el_osk_b_right = osk_doc->GetElementById("osk-b-right");
        el_osk_b_delete = osk_doc->GetElementById("osk-b-delete");
        el_osk_b_done = osk_doc->GetElementById("osk-b-done");
        el_osk_b_complete = osk_doc->GetElementById("osk-b-complete");
        el_osk_b_older = osk_doc->GetElementById("osk-b-older");

        osk_doc->Show();
        RefreshAccessibilityFromCvars();
        osk_ctx->Update();
        osk_dirty = true;
        return true;
    }

    float MeasureTextWidthPx(Rml::Element *el, const std::string &s) const
    {
        if (!el || s.empty()) return 0.0f;
        int w = Rml::ElementUtilities::GetStringWidth(el, s);
        if (w > 0) return static_cast<float>(w);
        return static_cast<float>(s.size()) * 8.0f * SafeDpRatio();
    }

    float CharAdvancePx(Rml::Element *el)
    {
        const Rml::FontFaceHandle fh = el ? el->GetFontFaceHandle() : 0;
        if (el == con_rows[0].segs[0] && fh != 0 &&
            fh == cached_log_font_handle && cached_log_char_adv > 0.0f) {
            return cached_log_char_adv;
        }
        if (el == el_con_edit_text && fh != 0 &&
            fh == cached_edit_font_handle && cached_edit_char_adv > 0.0f) {
            return cached_edit_char_adv;
        }
        if (el && fh != 0) {
            int w = Rml::ElementUtilities::GetStringWidth(el, "MMMMMMMMMM");
            if (w > 0) {
                float adv = static_cast<float>(w) * 0.1f;
                if (el == con_rows[0].segs[0]) {
                    cached_log_char_adv = adv;
                    cached_log_font_handle = fh;
                } else if (el == el_con_edit_text) {
                    cached_edit_char_adv = adv;
                    cached_edit_font_handle = fh;
                }
                return adv;
            }
        }
        return 8.0f * SafeDpRatio();
    }

    void MeasureCarets(Rml::Element *el, const std::string &s, std::vector<float> &out)
    {
        out.resize(s.size() + 1);
        out[0] = 0.0f;
        const Rml::FontFaceHandle fh = el ? el->GetFontFaceHandle() : 0;
        if (el == el_con_edit_text) {
            edit_carets_font_handle = fh;
        }
        if (s.empty()) return;

        /* Allocation-free O(L) exact glyph advance accumulation: matches RmlUi
         * text rendering for monospace, proportional fallback, and mixed glyphs. */
        if (el && fh != 0) {
            float acc = 0.0f;
            Rml::Character prior = Rml::Character::Null;
            size_t i = 0;
            while (i < s.size()) {
                unsigned char b = static_cast<unsigned char>(s[i]);
                size_t len = 1;
                Rml::Character cp = static_cast<Rml::Character>(b);
                if ((b & 0xE0u) == 0xC0u && i + 1 < s.size()) {
                    len = 2;
                    cp = static_cast<Rml::Character>(((b & 0x1Fu) << 6) |
                                                     (static_cast<unsigned char>(s[i + 1]) & 0x3Fu));
                } else if ((b & 0xF0u) == 0xE0u && i + 2 < s.size()) {
                    len = 3;
                    cp = static_cast<Rml::Character>(((b & 0x0Fu) << 12) |
                                                     ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
                                                     (static_cast<unsigned char>(s[i + 2]) & 0x3Fu));
                } else if ((b & 0xF8u) == 0xF0u && i + 3 < s.size()) {
                    len = 4;
                    cp = static_cast<Rml::Character>(((b & 0x07u) << 18) |
                                                     ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
                                                     ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) |
                                                     (static_cast<unsigned char>(s[i + 3]) & 0x3Fu));
                }
                int step = Rml::ElementUtilities::GetStringWidth(
                    el, Rml::StringView(s.data() + i, s.data() + i + len), prior);
                for (size_t k = 1; k < len; ++k) {
                    out[i + k] = acc;
                }
                acc += static_cast<float>(step);
                out[i + len] = acc;
                prior = cp;
                i += len;
            }
            return;
        }

        const float adv = CharAdvancePx(el);
        for (size_t i = 1; i <= s.size(); ++i) {
            out[i] = adv * static_cast<float>(i);
        }
    }

    void AppendWrappedRawLine(const ConsoleRawLine &rl, int wrap_cols)
    {
        wrap_scratch_plain.clear();
        wrap_scratch_cols.clear();
        wrap_scratch_plain.reserve(rl.timestamp.size() + rl.text.size());
        wrap_scratch_cols.reserve(rl.timestamp.size() + rl.text.size());

        for (unsigned char tc : rl.timestamp) {
            if (tc >= 32 && tc < 127) {
                wrap_scratch_plain.push_back(static_cast<char>(tc));
                wrap_scratch_cols.push_back(kTimestampRgb);
            }
        }

        uint32_t cur_rgb = ColorIndexToRgb(rl.color);
        const size_t tlen = rl.text.size();
        for (size_t k = 0; k < tlen; ++k) {
            unsigned char ch = static_cast<unsigned char>(rl.text[k]);
            if (ch == '^' && k + 1 < tlen && rl.text[k + 1] >= '0' && rl.text[k + 1] <= '9') {
                cur_rgb = CaretDigitToRgb(rl.text[k + 1]);
                ++k;
                continue;
            }
            bool alt = (ch & 0x80u) != 0;
            unsigned char ascii = ch & 0x7Fu;
            if (ascii < 32u || ascii >= 127u) {
                if (ascii == '\t') {
                    wrap_scratch_plain.push_back(' ');
                    wrap_scratch_cols.push_back(cur_rgb);
                }
                continue;
            }
            wrap_scratch_plain.push_back(static_cast<char>(ascii));
            wrap_scratch_cols.push_back(alt ? kAltColorRgb : cur_rgb);
        }

        if (wrap_scratch_plain.empty()) {
            WrappedLogLine w;
            w.raw_seq = rl.seq;
            wrapped_lines.push_back(std::move(w));
            return;
        }

        size_t pos = 0;
        while (pos < wrap_scratch_plain.size()) {
            size_t rem = wrap_scratch_plain.size() - pos;
            size_t take = std::min(rem, static_cast<size_t>(wrap_cols));
            if (take < rem) {
                size_t brk = take;
                while (brk > static_cast<size_t>(wrap_cols / 3) && wrap_scratch_plain[pos + brk - 1] != ' ') {
                    --brk;
                }
                if (brk > static_cast<size_t>(wrap_cols / 3) && wrap_scratch_plain[pos + brk - 1] == ' ') {
                    take = brk;
                }
            }
            WrappedLogLine w;
            w.text.assign(wrap_scratch_plain, pos, take);
            w.run_count = static_cast<uint8_t>(
                ConSplitColorRuns(wrap_scratch_cols.data() + pos, static_cast<int>(take),
                                  kConMaxSegments, w.run_starts, w.run_rgbs));
            w.raw_seq = rl.seq;
            wrapped_lines.push_back(std::move(w));
            pos += take;
        }
    }

    void RebuildWrappedLog()
    {
        float vp_w = el_con_log_vp ? el_con_log_vp->GetBox().GetSize(Rml::BoxArea::Content).x : (static_cast<float>(width) - 44.0f * SafeDpRatio());
        if (vp_w < 120.0f) vp_w = std::max(120.0f, static_cast<float>(width) - 44.0f * SafeDpRatio());
        float adv = CharAdvancePx(con_rows[0].segs[0]);
        int wrap_cols = std::clamp(static_cast<int>((vp_w - 8.0f * SafeDpRatio()) / std::max(adv, 4.0f)), 24, 240);

        if (con_state.log_generation == last_log_gen && wrap_cols == last_wrap_cols) {
            return;
        }

        const bool width_changed = (wrap_cols != last_wrap_cols);
        last_log_gen = con_state.log_generation;
        last_wrap_cols = wrap_cols;

        if (!host.con_get_raw_line_count || !host.con_get_raw_line) {
            wrapped_lines.clear();
            last_raw_count = 0;
            last_oldest_seq = 0;
            last_newest_seq = 0;
            log_sel_active = false;
            con_dirty = true;
            return;
        }

        int raw_count = host.con_get_raw_line_count();
        if (raw_count <= 0) {
            wrapped_lines.clear();
            last_raw_count = 0;
            last_oldest_seq = 0;
            last_newest_seq = 0;
            log_sel_active = false;
            con_dirty = true;
            return;
        }

        ConsoleRawLine first_rl, last_rl;
        bool have_first = host.con_get_raw_line(0, first_rl);
        bool have_last = host.con_get_raw_line(raw_count - 1, last_rl);

        /* Fast incremental append path: when wrap width is unchanged and no
         * older ring entries were evicted (same oldest seq, raw_count grew or
         * last line updated), only re-wrap from last_raw_count - 1 onward. */
        if (!width_changed && have_first && have_last &&
            last_raw_count > 0 && raw_count >= last_raw_count &&
            first_rl.seq == last_oldest_seq && !wrapped_lines.empty()) {
            /* Pop wrapped lines belonging to the previous tail raw line in case
             * it was extended in place (partial print without newline). */
            uint32_t tail_seq = last_newest_seq;
            while (!wrapped_lines.empty() && wrapped_lines.back().raw_seq == tail_seq) {
                wrapped_lines.pop_back();
            }
            int start_idx = std::max(0, last_raw_count - 1);
            ConsoleRawLine rl;
            for (int i = start_idx; i < raw_count; ++i) {
                if (host.con_get_raw_line(i, rl)) {
                    AppendWrappedRawLine(rl, wrap_cols);
                }
            }
            last_raw_count = raw_count;
            last_newest_seq = last_rl.seq;
            con_dirty = true;
            return;
        }

        /* Full rebuild (wrap width changed, log cleared, or ring wrapped/evicted) */
        if (width_changed || (have_first && first_rl.seq != last_oldest_seq)) {
            log_sel_active = false;
            log_dragging = false;
            dragging_log_to_edit = false;
        }
        wrapped_lines.clear();
        wrapped_lines.reserve(static_cast<size_t>(raw_count + 32));
        ConsoleRawLine rl;
        for (int i = 0; i < raw_count; ++i) {
            if (host.con_get_raw_line(i, rl)) {
                AppendWrappedRawLine(rl, wrap_cols);
            }
        }
        last_raw_count = raw_count;
        last_oldest_seq = have_first ? first_rl.seq : 0;
        last_newest_seq = have_last ? last_rl.seq : 0;
        con_dirty = true;
    }

    void GetOrderedLogSelection(int &l0, int &c0, int &l1, int &c1) const
    {
        if (log_sel_anchor_line < log_sel_end_line ||
            (log_sel_anchor_line == log_sel_end_line && log_sel_anchor_col <= log_sel_end_col)) {
            l0 = log_sel_anchor_line; c0 = log_sel_anchor_col;
            l1 = log_sel_end_line;    c1 = log_sel_end_col;
        } else {
            l0 = log_sel_end_line;    c0 = log_sel_end_col;
            l1 = log_sel_anchor_line; c1 = log_sel_anchor_col;
        }
    }

    std::string ExtractLogSelectionText() const
    {
        if (!log_sel_active || wrapped_lines.empty()) return {};
        int l0, c0, l1, c1;
        GetOrderedLogSelection(l0, c0, l1, c1);
        l0 = std::clamp(l0, 0, static_cast<int>(wrapped_lines.size()) - 1);
        l1 = std::clamp(l1, 0, static_cast<int>(wrapped_lines.size()) - 1);
        if (l0 == l1 && c0 == c1) return {};

        std::string out;
        for (int li = l0; li <= l1; ++li) {
            const std::string &txt = wrapped_lines[static_cast<size_t>(li)].text;
            int s = (li == l0) ? std::clamp(c0, 0, static_cast<int>(txt.size())) : 0;
            int e = (li == l1) ? std::clamp(c1, 0, static_cast<int>(txt.size())) : static_cast<int>(txt.size());
            if (e > s) {
                out.append(txt, static_cast<size_t>(s), static_cast<size_t>(e - s));
            }
            if (li < l1) out.push_back('\n');
        }
        return out;
    }

    bool IsPointInsideLogSelection(int line_idx, int col) const
    {
        if (!log_sel_active) return false;
        int l0, c0, l1, c1;
        GetOrderedLogSelection(l0, c0, l1, c1);
        if (l0 == l1 && c0 == c1) return false;
        if (line_idx < l0 || line_idx > l1) return false;
        if (line_idx == l0 && col < c0) return false;
        if (line_idx == l1 && col > c1) return false;
        return true;
    }

    /* ========================================================================
     * Completion Engine Wiring
     * ======================================================================== */

    void InvalidateCompletion()
    {
        comp_query_cursor = -1;
        DismissCompletions();
    }

    void DismissCompletions()
    {
        // Leave the snapshot valid until the caret or text changes.
        comp_open = comp_cycling = comp_user_navigated = false;
        comp_dragging = false;
        comp_hovered = -1;
        comp_ghost_suffix.clear();
        con_dirty = true;
    }

    void ClearArgumentCache()
    {
        cached_arg_context.clear();
        cached_arg_list.clear();
        cached_arg_labels.clear();
        cached_strip_quotes = false;
    }

    // Only supplement the generic current/default-value generator. Custom
    // generators know which backends, devices or files are actually available.
    void AddSettingChoices(const std::string &name)
    {
        const auto *spec = host.get_profile_key ? Com_GameUI_SpecByKey(host.get_profile_key().c_str()) : nullptr;
        for (const auto &setting : GetSettingDefs()) {
            if (name != setting.key || !IsSettingVisibleForCaps(setting, spec ? spec->caps : FNTECH2_UICAP_NONE))
                continue;
            for (const auto &choice : setting.choices) {
                cached_arg_labels.emplace(choice.first, choice.second);
                cached_arg_list.emplace_back(choice.first);
            }
            break;
        }
    }

    bool FindCompletionCvar(const std::string &name, ConsoleCvarEntry &out) const
    {
        if (name.empty()) return false;
        if (host.con_find_cvar) return host.con_find_cvar(name, out);
        if (host.con_enum_cvars) {
            for (const auto &cv : host.con_enum_cvars()) {
                if (cv.name == name) {
                    out = cv;
                    return true;
                }
            }
        }
        return false;
    }

    bool CurrentTokenIs(const std::string &value) const
    {
        int start = comp_seg.token_start;
        int end = comp_seg.token_end;
        if (end > start && con_state.text[start] == '"') {
            if (end - start < 2 || con_state.text[end - 1] != '"') return false;
            ++start;
            --end;
        }
        return con_state.text.compare(start, end - start, value) == 0;
    }

    void RebuildCompletions(bool force_open)
    {
        if (!con_state.open || con_state.private_start >= 0 || (!force_open && (!con_state.completion_popup ||
                                                con_state.sel_start < con_state.sel_end))) {
            if (comp_open || comp_query_cursor >= 0) InvalidateCompletion();
            return;
        }
        if (!force_open && con_state.text == comp_query_edit && con_state.cursor_pos == comp_query_cursor)
            return;

        InvalidateCompletion();
        comp_query_cursor = con_state.cursor_pos;
        comp_seg = ConAnalyzeEditLine(con_state.text, con_state.cursor_pos);
        comp_items.clear();
        comp_selected = comp_scroll = 0;

        const auto &cmd = comp_seg.command_name;
        const auto &needle = comp_seg.partial;
        const bool argument = comp_seg.arg_index > 0;
        const bool set = cmd == "set" || cmd == "seta" || cmd == "setu" || cmd == "sets";
        const bool cvar_name = comp_seg.arg_index == 1 &&
            (set || cmd == "toggle" || cmd == "inc" || cmd == "dec");
        comp_choice_arg = cvar_name;
        ConsoleCvarEntry cv;
        const auto &target = (set || cmd == "toggle") ? comp_seg.first_arg : cmd;
        const bool variable = argument && !cvar_name && FindCompletionCvar(target, cv);
        if (variable && cv.is_private) {
            ClearArgumentCache();
            comp_query_edit.clear();
            comp_seg = {};
            return;
        }
        comp_query_edit = con_state.text;
        const bool wildcard = needle.find_first_of("*?") != std::string::npos;
        const bool allow_fuzzy = wildcard || (needle.size() >= 2 && !(argument && ConNumericArgument(needle)));
        bool have_prefix = false;

        auto add = [&](const std::string &name, ConCandidateKind kind,
                       const ConsoleCvarEntry *entry = nullptr, bool active = false) {
            if (name.empty() || name.find_first_of("\"\r\n") != std::string::npos) return;
            int score = 0;
            bool fuzzy = false;
            if (!ConScoreCompletionCandidate(name, needle, score, fuzzy, comp_scratch_mask,
                                             allow_fuzzy && !have_prefix)) return;
            if (!fuzzy) have_prefix = true;
            ConCompletionItem item;
            item.text = name;
            item.kind = kind;
            if (entry) {
                item.value = entry->is_private ? "<redacted>" : entry->value;
                if (!entry->is_private) item.def_value = entry->default_value;
                if (entry->flags) item.flags_str = FormatCvarFlags(entry->flags);
                item.value_modified = !entry->is_private && entry->modified;
            } else if (kind == ConCandidateKind::Arg) {
                auto label = cached_arg_labels.find(name);
                if (label != cached_arg_labels.end()) item.value = label->second;
                if (active) item.value = item.value.empty() ? "*" : "* " + item.value;
            }
            item.is_fuzzy = fuzzy;
            item.score = score;
            item.match_mask = comp_scratch_mask;
            comp_items.push_back(std::move(item));
        };

        if (!argument || cvar_name) {
            ClearArgumentCache();
            if (!argument && needle.empty() && !force_open) return;
            if (!argument && host.con_enum_commands) {
                for (const auto &name : host.con_enum_commands())
                    add(name, ConCandidateKind::Command);
            }
            if (host.con_enum_cvars) {
                for (const auto &entry : host.con_enum_cvars())
                    add(entry.name, ConCandidateKind::Cvar, &entry);
            }
            if (!argument && host.con_enum_aliases) {
                for (const auto &name : host.con_enum_aliases())
                    add(name, ConCandidateKind::Alias);
            }
        } else if (host.con_enum_arg_completions) {
            // Generators can depend on earlier arguments (set, bind, alias,
            // toggle, options). Reuse the expensive file list while typing.
            std::string context = con_state.text.substr(comp_seg.cmd_start,
                                                       comp_seg.token_start - comp_seg.cmd_start);
            if (!needle.empty() && needle.front() == '-') context += '-';
            if (context != cached_arg_context) {
                ClearArgumentCache();
                cached_arg_context = std::move(context);
                cached_arg_list = host.con_enum_arg_completions(con_state.text, con_state.cursor_pos,
                                                               cached_strip_quotes);
                if (variable && cv.default_generator &&
                    (comp_seg.arg_index == (set ? 2 : 1) || cmd == "toggle"))
                    AddSettingChoices(cv.name);
            }

            const bool paths = !wildcard && (cmd == "exec" || cmd == "map" || cmd == "gamemap" ||
                cmd == "demomap" || cmd == "changelevel" || cmd == "demo" || cmd == "play" ||
                cmd == "writeconfig" || cmd == "mvdplay");
            comp_choice_arg = paths || (variable && (!cv.default_generator || !cached_arg_labels.empty()));
            for (const auto &a : cached_arg_list) {
                // The VFS supplies recursive paths. Show one level at a time
                // for a path prefix, but allow a fuzzy search by basename.
                if (paths && a.size() > needle.size() &&
                    std::equal(needle.begin(), needle.end(), a.begin(), [](char x, char y) {
                        return ConLowerChar(x) == ConLowerChar(y);
                    })) {
                    size_t slash = a.find('/', needle.size());
                    if (slash != std::string::npos) {
                        add(a.substr(0, slash + 1), ConCandidateKind::Arg);
                        continue;
                    }
                }
                add(a, ConCandidateKind::Arg, nullptr, variable && a == cv.value);
            }
        }

        ConSortCompletionItems(comp_items);
        if (comp_items.empty()) return;
        comp_has_fuzzy = comp_items.front().is_fuzzy;
        if (comp_has_fuzzy && !wildcard && comp_items.size() > 128)
            comp_items.resize(128);

        for (size_t i = 0; i < comp_items.size(); ++i) {
            if (CurrentTokenIs(comp_items[i].text)) {
                comp_selected = static_cast<int>(i);
                if (!force_open && comp_items.size() == 1 && con_state.cursor_pos == comp_seg.token_end &&
                    !Completion_IsDirectory(comp_items[i].text.c_str()))
                    return;
                break;
            }
        }
        comp_open = true;
        UpdateGhostSuffix();
    }

    void UpdateGhostSuffix()
    {
        comp_ghost_suffix.clear();
        if (!comp_open || comp_cycling || comp_has_fuzzy || comp_items.empty() ||
            con_state.cursor_pos != static_cast<int>(con_state.text.size()) ||
            comp_seg.partial_end != con_state.cursor_pos) return;
        comp_ghost_suffix = ConComputeGhostSuffix(comp_seg.partial, comp_items[comp_selected].text, true);
    }

    void ApplyCompletionText(const std::string &value, completion_edit_t edit)
    {
        if (!host.con_set_edit || !host.con_get_state) return;
        char next[MAX_FIELD_TEXT];
        int cursor = Completion_Replace(next, MAX_FIELD_TEXT - 1, con_state.text.c_str(), comp_seg,
                                        value.c_str(), edit, con_state.command_prefix, cached_strip_quotes);
        if (cursor < 0) return;
        const bool directory = Completion_IsDirectory(value.c_str());
        const auto tail = con_state.text.size() - comp_seg.token_end;
        const bool prefixed = con_state.command_prefix && con_state.text[0] != '/' && con_state.text[0] != '\\';
        host.con_set_edit(next, cursor, -1);
        host.con_get_state(con_state);
        log_sel_active = false;
        comp_ghost_suffix.clear();
        con_dirty = true;
        if (edit == COMPLETION_CYCLE) {
            // Keep the siblings and the original highlighting even across
            // render frames. Only the range occupied by this choice changes.
            comp_seg.token_start += prefixed;
            comp_seg.token_end = static_cast<int>(con_state.text.size() - tail);
            comp_query_edit = con_state.text;
            comp_query_cursor = con_state.cursor_pos;
            comp_cycling = true;
            return;
        }
        if (edit == COMPLETION_EXTEND || directory) {
            RebuildCompletions(true);
        } else {
            DismissCompletions();
            comp_query_edit = con_state.text;
            comp_query_cursor = con_state.cursor_pos;
            ClearArgumentCache();
        }
    }

    void MoveCompletionSelection(int delta)
    {
        if (!comp_open || comp_items.empty()) return;
        int n = static_cast<int>(comp_items.size());
        comp_selected = ((comp_selected + delta) % n + n) % n;
        comp_user_navigated = true;
        int vis = std::max(1, comp_visible_rows);
        comp_scroll = std::clamp(comp_scroll, std::max(0, comp_selected - vis + 1), comp_selected);
        UpdateGhostSuffix();
        con_dirty = true;
    }

    void ScrollCompletionTo(int y)
    {
        auto *track = el_con_comp_scroll_track;
        if (!track || !comp_open || comp_visible_rows < 1) return;
        int limit = static_cast<int>(comp_items.size()) - comp_visible_rows;
        if (limit <= 0) return;
        float top = track->GetAbsoluteOffset(Rml::BoxArea::Border).y;
        float size = track->GetBox().GetSize(Rml::BoxArea::Border).y;
        float frac = std::clamp((y - top) / std::max(size, 1.0f), 0.0f, 1.0f);
        comp_scroll = static_cast<int>(frac * limit + 0.5f);
        // Move the selection into the new viewport so publishing the card
        // cannot snap the thumb back to the old selection on the next frame.
        comp_selected = std::clamp(comp_selected, comp_scroll, comp_scroll + comp_visible_rows - 1);
        comp_hovered = -1;
        comp_user_navigated = true;
        UpdateGhostSuffix();
        con_dirty = true;
    }

    void TriggerTabCompletion(int direction)
    {
        RebuildCompletions(false);
        if (!comp_open) RebuildCompletions(true);
        if (!comp_open) return;
        const int count = static_cast<int>(comp_items.size());
        if (count == 1 || comp_user_navigated) {
            ApplyCompletionText(comp_items[comp_selected].text, COMPLETION_ACCEPT);
            return;
        }
        if (direction > 0 && !comp_cycling && !comp_has_fuzzy) {
            std::string common = ConLongestCommonPrefix(comp_items);
            if (common.size() > comp_seg.partial.size()) {
                ApplyCompletionText(common, COMPLETION_EXTEND);
                return;
            }
        }
        if (comp_cycling || CurrentTokenIs(comp_items[comp_selected].text))
            comp_selected = (comp_selected + direction + count) % count;
        else
            comp_selected = direction < 0 ? count - 1 : 0;
        ApplyCompletionText(comp_items[comp_selected].text, COMPLETION_CYCLE);
    }

    bool AcceptGhost()
    {
        RebuildCompletions(false);
        if (comp_ghost_suffix.empty()) return false;
        ApplyCompletionText(comp_items[comp_selected].text, COMPLETION_ACCEPT);
        return true;
    }

    bool AcceptOnEnter()
    {
        RebuildCompletions(false);
        if (!comp_open) return false;
        const auto &value = comp_items[comp_selected].text;
        // Preserve literal numbers, free-form input and empty arguments.
        // A highlighted choice already on the line must run on this Enter.
        if (comp_cycling && Completion_IsDirectory(value.c_str())) {
            ApplyCompletionText(value, COMPLETION_ACCEPT);
            return true;
        }
        bool chat = con_state.command_prefix && con_state.text[0] != '/' && con_state.text[0] != '\\';
        bool typed_prefix = !chat && !comp_has_fuzzy && !comp_seg.partial.empty() &&
                            con_state.cursor_pos == comp_seg.token_end;
        if (!CurrentTokenIs(value) && (comp_user_navigated || (typed_prefix &&
            (!comp_seg.arg_index || (comp_choice_arg && !ConNumericArgument(comp_seg.partial)))))) {
            ApplyCompletionText(value, COMPLETION_ACCEPT);
            return true;
        }
        InvalidateCompletion();
        ClearArgumentCache();
        return false;
    }

    /* ========================================================================
     * Console Rendering & DOM Publish
     * ======================================================================== */

    void PublishConsoleDom(const std::vector<ConsoleRawLine> *prefetched_notify = nullptr)
    {
        if (!con_doc) return;
        const float dpr = SafeDpRatio();

        /* 1. Notify bands (visible only when console closed and con_noPrint == 0) */
        bool show_panel = (con_state.open || con_state.current_height > 0.005f);
        bool any_notify = false;
        if (!show_panel && !con_state.no_print && !notify.suppressed && (prefetched_notify || host.con_get_notify_lines)) {
            std::vector<ConsoleRawLine> local_nlines;
            const std::vector<ConsoleRawLine> &nlines = prefetched_notify
                ? *prefetched_notify
                : (local_nlines = host.con_get_notify_lines(kConMaxNotifyRows));
            for (int i = 0; i < kConMaxNotifyRows; ++i) {
                if (i < static_cast<int>(nlines.size()) && nlines[i].notify_alpha > 0.01f) {
                    any_notify = true;
                    const std::string &txt = nlines[i].text;
                    int aq = static_cast<int>(nlines[i].notify_alpha * 100.0f + 0.5f);
                    const bool text_changed = (last_notify_text[i] != txt);
                    const bool was_hidden = (last_notify_alpha_q[i] < 0);
                    const bool alpha_changed = (last_notify_alpha_q[i] != aq);
                    if (text_changed || alpha_changed) {
                        last_notify_alpha_q[i] = aq;
                        if (el_con_notify[i]) {
                            if (text_changed || was_hidden) {
                                last_notify_text[i] = txt;
                                wrap_scratch_plain.clear();
                                wrap_scratch_cols.clear();
                                wrap_scratch_plain.reserve(txt.size());
                                wrap_scratch_cols.reserve(txt.size());
                                uint32_t cur_rgb = ColorIndexToRgb(nlines[i].color);
                                for (size_t k = 0; k < txt.size(); ++k) {
                                    unsigned char ch = static_cast<unsigned char>(txt[k]);
                                    if (ch == '^' && k + 1 < txt.size() && txt[k + 1] >= '0' && txt[k + 1] <= '9') {
                                        cur_rgb = CaretDigitToRgb(txt[k + 1]);
                                        ++k;
                                        continue;
                                    }
                                    bool alt = (ch & 0x80u) != 0;
                                    unsigned char ascii = ch & 0x7Fu;
                                    if (ascii < 32u || ascii >= 127u) {
                                        if (ascii == '\t') {
                                            wrap_scratch_plain.push_back(' ');
                                            wrap_scratch_cols.push_back(cur_rgb);
                                        }
                                        continue;
                                    }
                                    wrap_scratch_plain.push_back(static_cast<char>(ascii));
                                    wrap_scratch_cols.push_back(alt ? kAltColorRgb : cur_rgb);
                                }
                                int starts[kConMaxSegments];
                                uint32_t rgbs[kConMaxSegments];
                                int nruns = wrap_scratch_plain.empty() ? 0
                                    : ConSplitColorRuns(wrap_scratch_cols.data(),
                                                        static_cast<int>(wrap_scratch_plain.size()),
                                                        kConMaxSegments, starts, rgbs);
                                for (int s = 0; s < kConMaxSegments; ++s) {
                                    Rml::Element *seg = el_con_notify_segs[i][s];
                                    if (!seg) continue;
                                    if (s < nruns) {
                                        int beg = starts[s];
                                        int end = (s + 1 < nruns) ? starts[s + 1] : static_cast<int>(wrap_scratch_plain.size());
                                        SetElementPlainText(seg, wrap_scratch_plain.substr(static_cast<size_t>(beg), static_cast<size_t>(end - beg)));
                                        seg->SetProperty("color", RgbToHex(rgbs[s]));
                                    } else {
                                        SetElementPlainText(seg, "");
                                    }
                                }
                                SetHidden(el_con_notify[i], false);
                            }
                            char op[16];
                            std::snprintf(op, sizeof(op), "%.2f", nlines[i].notify_alpha);
                            el_con_notify[i]->SetProperty("opacity", op);
                            con_dirty = true;
                        }
                    }
                } else if (!last_notify_text[i].empty() || last_notify_alpha_q[i] >= 0) {
                    last_notify_text[i].clear();
                    last_notify_alpha_q[i] = -1;
                    SetHidden(el_con_notify[i], true);
                    con_dirty = true;
                }
            }
        } else if (last_notify_vis) {
            for (int i = 0; i < kConMaxNotifyRows; ++i) {
                last_notify_text[i].clear();
                last_notify_alpha_q[i] = -1;
                SetHidden(el_con_notify[i], true);
            }
        }
        if (last_notify_vis != any_notify) {
            last_notify_vis = any_notify;
            SetHidden(el_con_notify_wrap, !any_notify);
            con_dirty = true;
        }
        if (any_notify && el_con_notify_wrap &&
            (notify.left_dp != last_notify_left_dp || notify.top_dp != last_notify_top_dp)) {
            last_notify_left_dp = notify.left_dp;
            last_notify_top_dp = notify.top_dp;
            char lbuf[32], tbuf[32];
            std::snprintf(lbuf, sizeof(lbuf), "%ddp", notify.left_dp);
            std::snprintf(tbuf, sizeof(tbuf), "%ddp", notify.top_dp);
            el_con_notify_wrap->SetProperty("left", lbuf);
            el_con_notify_wrap->SetProperty("top", tbuf);
            con_dirty = true;
        }

        /* 2. Pull-down console panel visibility, height, alpha & slide */
        if (last_panel_vis != show_panel) {
            last_panel_vis = show_panel;
            SetHidden(el_con_panel, !show_panel);
            con_dirty = true;
        }
        if (!show_panel) return;

        const float canvas_h_dp = static_cast<float>(height) / dpr;
        float osk_limit_dp = 0.0f;
        if (osk_active && osk_serving_console) {
            osk_limit_dp = std::max(kConMinPanelDp, canvas_h_dp - (kOskConsolePanelHeightDp + kOskConsoleBottomGapDp + 8.0f));
        }

        float target_frac = std::clamp(con_state.dest_height > 0.05f ? con_state.dest_height : con_state.current_height, 0.1f, 1.0f);
        float panel_h_dp = target_frac * canvas_h_dp;
        if (osk_limit_dp > 0.0f && panel_h_dp > osk_limit_dp) panel_h_dp = osk_limit_dp;
        panel_h_dp = std::clamp(panel_h_dp, kConMinPanelDp, canvas_h_dp);

        float slide_frac = (target_frac > 0.001f) ? std::clamp(con_state.current_height / target_frac, 0.0f, 1.0f) : 1.0f;
        float panel_top_dp = -(1.0f - slide_frac) * panel_h_dp;

        if (std::fabs(panel_h_dp - last_panel_h_dp) > 0.25f) {
            last_panel_h_dp = panel_h_dp;
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.1fdp", panel_h_dp);
            if (el_con_panel) el_con_panel->SetProperty("height", buf);
            con_dirty = true;
        }
        if (std::fabs(panel_top_dp - last_panel_top_dp) > 0.25f) {
            last_panel_top_dp = panel_top_dp;
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.1fdp", panel_top_dp);
            if (el_con_panel) el_con_panel->SetProperty("top", buf);
            con_dirty = true;
        }
        int alpha_q = (opaque_backing || high_contrast)
            ? 255
            : static_cast<int>(std::clamp(con_state.alpha, 0.25f, 1.0f) * 255.0f + 0.5f);
        if (alpha_q != last_panel_alpha_q) {
            last_panel_alpha_q = alpha_q;
            if (el_con_bg) {
                if (opaque_backing || high_contrast) {
                    el_con_bg->RemoveProperty("opacity");
                } else {
                    char op[16];
                    std::snprintf(op, sizeof(op), "%.2f", std::clamp(con_state.alpha, 0.25f, 1.0f));
                    el_con_bg->SetProperty("opacity", op);
                }
            } else if (el_con_panel) {
                if (opaque_backing || high_contrast) {
                    el_con_panel->RemoveProperty("background-color");
                } else {
                    char bg[48];
                    std::snprintf(bg, sizeof(bg), "rgba(10, 15, 21, %d)", alpha_q);
                    el_con_panel->SetProperty("background-color", bg);
                }
            }
            con_dirty = true;
        }

        /* 3. Title bar pills, clock & version */
        std::string pkey = host.get_profile_key ? host.get_profile_key() : "q2";
        std::string rname = host.get_renderer_name ? host.get_renderer_name() : "opengl";
        const bool blendo = pkey == "gravitybone" || pkey == "tfol";
        std::string pill = (blendo && host.get_profile_title ? host.get_profile_title() : pkey) + " | " + rname;
        for (char &c : pill) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - ('a' - 'A'));
        }
        const bool profile_changed = pill != last_profile_pill;
        if (profile_changed) {
            last_profile_pill = pill;
            SetElementPlainText(el_con_profile_pill, pill);
            con_dirty = true;
        }
        if (profile_changed || con_state.remote_mode != last_remote) {
            last_remote = con_state.remote_mode;
            SetHidden(el_con_mode_pill, !con_state.remote_mode);
            SetElementPlainText(el_con_chevron, con_state.remote_mode ? "#" : blendo ? "]" : ">");
            con_dirty = true;
        }
        if (con_state.clock_str != last_clock_str) {
            last_clock_str = con_state.clock_str;
            SetHidden(el_con_clock, con_state.clock_str.empty());
            SetElementPlainText(el_con_clock, con_state.clock_str);
            con_dirty = true;
        }
        std::string ver = con_state.show_version ? con_state.version_str : "";
        if (ver != last_version_str) {
            last_version_str = ver;
            SetHidden(el_con_version, ver.empty());
            SetElementPlainText(el_con_version, ver);
            con_dirty = true;
        }

        /* 4. Status / Download bar */
        if (con_state.status_line != last_status_line || con_state.download_percent != last_download_pct) {
            last_status_line = con_state.status_line;
            last_download_pct = con_state.download_percent;
            bool show_st = !con_state.status_line.empty();
            SetHidden(el_con_status_bar, !show_st);
            if (show_st) {
                SetElementPlainText(el_con_status_text, con_state.status_line);
                if (el_con_status_fill) {
                    char wbuf[24];
                    std::snprintf(wbuf, sizeof(wbuf), "%d%%", con_state.has_download ? con_state.download_percent : 100);
                    el_con_status_fill->SetProperty("width", wbuf);
                }
            }
            con_dirty = true;
        }

        /* 5. Log viewport wrapping, smooth scroll & colored runs */
        RebuildWrappedLog();

        float log_h_dp = el_con_log_vp ? (el_con_log_vp->GetBox().GetSize(Rml::BoxArea::Content).y / dpr)
                                       : std::max(16.0f, panel_h_dp - 86.0f);
        if (log_h_dp < 16.0f) log_h_dp = std::max(16.0f, panel_h_dp - 86.0f);

        const int total_w = static_cast<int>(wrapped_lines.size());
        int est_vis = std::max(1, ConVisibleLogSlots(log_h_dp, kConRowHeightDp, 0.0f, kConMaxRows));
        int scrollable = std::max(0, total_w - est_vis);
        float max_back = static_cast<float>(scrollable > 0 ? scrollable : std::max(0, total_w - 1));
        float smooth_back = std::clamp(con_state.smooth_display, 0.0f, max_back);
        int base_back = static_cast<int>(std::floor(smooth_back));
        float frac_rows = smooth_back - static_cast<float>(base_back);
        int vis_slots = ConVisibleLogSlots(log_h_dp, kConRowHeightDp, frac_rows, kConMaxRows);
        int draw_slots = std::min(kConMaxRows, vis_slots + (frac_rows > 0.01f ? 1 : 0));
        last_visible_rows = std::max(1, vis_slots);

        int bottom_q = static_cast<int>(std::lround(-frac_rows * kConRowHeightDp * 100.0f));
        if (el_con_log_rows && bottom_q != last_log_bottom_q) {
            last_log_bottom_q = bottom_q;
            char bbuf[24];
            std::snprintf(bbuf, sizeof(bbuf), "%.2fdp", static_cast<float>(bottom_q) * 0.01f);
            el_con_log_rows->SetProperty("bottom", bbuf);
            con_dirty = true;
        }

        int sel_l0 = 0, sel_c0 = 0, sel_l1 = 0, sel_c1 = 0;
        if (log_sel_active) GetOrderedLogSelection(sel_l0, sel_c0, sel_l1, sel_c1);

        const float log_adv = CharAdvancePx(con_rows[0].segs[0]);

        for (int dom_idx = 0; dom_idx < kConMaxRows; ++dom_idx) {
            int slot_from_bottom = (kConMaxRows - 1) - dom_idx;
            CachedRowDom &rd = con_rows[dom_idx];
            if (slot_from_bottom >= draw_slots) {
                if (rd.row && !rd.row->IsClassSet("hidden")) {
                    SetHidden(rd.row, true);
                    con_dirty = true;
                }
                continue;
            }

            if (rd.row && rd.row->IsClassSet("hidden")) {
                SetHidden(rd.row, false);
                con_dirty = true;
            }

            int line_idx = (total_w - 1) - base_back - slot_from_bottom;
            if (line_idx < 0 || line_idx >= total_w) {
                for (int s = 0; s < kConMaxSegments; ++s) {
                    if (!rd.seg_text[s].empty()) {
                        rd.seg_text[s].clear();
                        SetElementPlainText(rd.segs[s], "");
                        con_dirty = true;
                    }
                }
                if (rd.sel_vis) {
                    rd.sel_vis = false;
                    SetHidden(rd.sel, true);
                    con_dirty = true;
                }
                continue;
            }

            const WrappedLogLine &wl = wrapped_lines[static_cast<size_t>(line_idx)];
            const int nruns = wl.run_count;

            for (int s = 0; s < kConMaxSegments; ++s) {
                if (s < nruns) {
                    int beg = wl.run_starts[s];
                    int end = (s + 1 < nruns) ? wl.run_starts[s + 1] : static_cast<int>(wl.text.size());
                    const size_t chunk_len = static_cast<size_t>(end - beg);
                    const uint32_t rgb = wl.run_rgbs[s];
                    if (rd.seg_text[s].size() != chunk_len ||
                        rd.seg_text[s].compare(0, chunk_len, wl.text, static_cast<size_t>(beg), chunk_len) != 0 ||
                        rd.seg_rgb[s] != rgb) {
                        rd.seg_text[s].assign(wl.text, static_cast<size_t>(beg), chunk_len);
                        rd.seg_rgb[s] = rgb;
                        if (rd.segs[s]) {
                            SetElementPlainText(rd.segs[s], rd.seg_text[s]);
                            // Let the Blendo themes color ordinary output.
                            // Reused segments may still have an explicit color from a previous line.
                            if (blendo && rgb == kDefaultConsoleRgb)
                                rd.segs[s]->RemoveProperty("color");
                            else
                                rd.segs[s]->SetProperty("color", RgbToHex(rgb));
                        }
                        con_dirty = true;
                    }
                } else if (!rd.seg_text[s].empty()) {
                    rd.seg_text[s].clear();
                    SetElementPlainText(rd.segs[s], "");
                    con_dirty = true;
                }
            }

            /* Selection highlight band on this row */
            bool has_sel = log_sel_active && (sel_l0 != sel_l1 || sel_c0 != sel_c1) &&
                           line_idx >= sel_l0 && line_idx <= sel_l1;
            if (has_sel) {
                int len_i = static_cast<int>(wl.text.size());
                int cs = (line_idx == sel_l0) ? std::clamp(sel_c0, 0, len_i) : 0;
                int ce = (line_idx == sel_l1) ? std::clamp(sel_c1, 0, len_i) : std::max(len_i, 1);
                if (ce <= cs) {
                    if (rd.sel_vis) {
                        rd.sel_vis = false;
                        SetHidden(rd.sel, true);
                        con_dirty = true;
                    }
                } else {
                    float x0 = static_cast<float>(cs) * log_adv;
                    float x1 = (ce <= len_i)
                        ? (static_cast<float>(ce) * log_adv)
                        : (static_cast<float>(len_i + 1) * log_adv);
                    int lx = static_cast<int>(x0 + 0.5f);
                    int lw = std::max(4, static_cast<int>(x1 - x0 + 0.5f));
                    if (!rd.sel_vis || rd.sel_left_px != lx || rd.sel_width_px != lw) {
                        rd.sel_vis = true;
                        rd.sel_left_px = lx;
                        rd.sel_width_px = lw;
                        if (rd.sel) {
                            SetHidden(rd.sel, false);
                            char lbuf[24], wbuf[24];
                            std::snprintf(lbuf, sizeof(lbuf), "%dpx", lx);
                            std::snprintf(wbuf, sizeof(wbuf), "%dpx", lw);
                            rd.sel->SetProperty("left", lbuf);
                            rd.sel->SetProperty("width", wbuf);
                        }
                        con_dirty = true;
                    }
                }
            } else if (rd.sel_vis) {
                rd.sel_vis = false;
                SetHidden(rd.sel, true);
                con_dirty = true;
            }
        }

        /* Scrolled-back count pill */
        std::string sp;
        if (con_state.display_line > 0) {
            char buf[48];
            std::snprintf(buf, sizeof(buf), "%d line%s below",
                          con_state.display_line, con_state.display_line == 1 ? "" : "s");
            sp = buf;
        }
        if (sp != last_scroll_pill) {
            last_scroll_pill = sp;
            SetHidden(el_con_scroll_pill, sp.empty());
            if (!sp.empty()) SetElementPlainText(el_con_scroll_pill, sp);
            con_dirty = true;
        }

        /* Scrollbar thumb & hover state */
        float scroll_pos = 1.0f;
        int sb_scrollable = std::max(0, total_w - last_visible_rows);
        if (sb_scrollable > 0) {
            scroll_pos = 1.0f - std::clamp(smooth_back / static_cast<float>(sb_scrollable), 0.0f, 1.0f);
        }
        float top_pct = 0.0f, size_pct = 100.0f;
        ConComputeThumbPercent(last_visible_rows, total_w, scroll_pos, 10.0f, top_pct, size_pct);
        int top_q = static_cast<int>(top_pct * 10.0f + 0.5f);
        int size_q = static_cast<int>(size_pct * 10.0f + 0.5f);
        if (top_q != last_sb_top_pct || size_q != last_sb_size_pct) {
            last_sb_top_pct = top_q;
            last_sb_size_pct = size_q;
            if (el_con_sb_thumb) {
                char tbuf[24], hbuf[24];
                std::snprintf(tbuf, sizeof(tbuf), "%.1f%%", top_pct);
                std::snprintf(hbuf, sizeof(hbuf), "%.1f%%", size_pct);
                el_con_sb_thumb->SetProperty("top", tbuf);
                el_con_sb_thumb->SetProperty("height", hbuf);
            }
            con_dirty = true;
        }
        bool want_sb_hover = sb_hovered || sb_dragging;
        if (want_sb_hover != last_sb_hovered) {
            last_sb_hovered = want_sb_hover;
            if (el_con_sb_track) el_con_sb_track->SetClass("hovered", want_sb_hover);
            con_dirty = true;
        }

        /* 6. Edit line, horizontal scroll, selection band, ghost text & caret */
        std::string visible = con_state.text;
        if (con_state.private_start >= 0 && static_cast<size_t>(con_state.private_start) < visible.size())
            std::fill(visible.begin() + con_state.private_start, visible.end(), '*');
        const Rml::FontFaceHandle edit_fh = el_con_edit_text ? el_con_edit_text->GetFontFaceHandle() : 0;
        const bool text_changed = (cached_edit_text != visible);
        if (text_changed || edit_carets.size() != visible.size() + 1 ||
            (edit_fh != 0 && edit_carets_font_handle != edit_fh)) {
            if (text_changed) {
                cached_edit_text = std::move(visible);
            }
            MeasureCarets(el_con_edit_text, cached_edit_text, edit_carets);
            if (text_changed) {
                RebuildCompletions(false);
            }
        } else if (con_state.cursor_pos != comp_query_cursor || !con_state.completion_popup ||
                   con_state.sel_start < con_state.sel_end) {
            RebuildCompletions(false);
        }

        float field_w_px = el_con_edit_field
            ? el_con_edit_field->GetBox().GetSize(Rml::BoxArea::Content).x
            : 0.0f;
        if (field_w_px < 60.0f) {
            field_w_px = std::max(120.0f, static_cast<float>(width) - 110.0f * dpr);
        }

        int cur_col = std::clamp(con_state.cursor_pos, 0, static_cast<int>(cached_edit_text.size()));
        if (edit_scroll_col > cur_col) edit_scroll_col = cur_col;
        float adv_edit = CharAdvancePx(el_con_edit_text);
        float max_visible_w = std::max(16.0f * dpr, field_w_px - 16.0f * dpr);
        float edit_total_w = ConCaretOffset(edit_carets.data(), static_cast<int>(edit_carets.size()),
                                            static_cast<int>(cached_edit_text.size()), adv_edit);
        if (edit_total_w <= max_visible_w) {
            edit_scroll_col = 0;
        } else {
            while (edit_scroll_col > 0 &&
                   (edit_total_w - ConCaretOffset(edit_carets.data(), static_cast<int>(edit_carets.size()),
                                                  edit_scroll_col - 1, adv_edit)) <= max_visible_w) {
                edit_scroll_col--;
            }
        }
        while (edit_scroll_col < cur_col &&
               (ConCaretOffset(edit_carets.data(), static_cast<int>(edit_carets.size()), cur_col, adv_edit) -
                ConCaretOffset(edit_carets.data(), static_cast<int>(edit_carets.size()), edit_scroll_col, adv_edit)) >
               max_visible_w) {
            edit_scroll_col++;
        }

        std::string vis_edit = cached_edit_text.substr(static_cast<size_t>(edit_scroll_col));
        if (vis_edit != last_vis_edit_text) {
            last_vis_edit_text = vis_edit;
            SetElementPlainText(el_con_edit_text, vis_edit);
            con_dirty = true;
        }
        if (comp_ghost_suffix != last_ghost_text) {
            last_ghost_text = comp_ghost_suffix;
            SetElementPlainText(el_con_edit_ghost, comp_ghost_suffix);
            con_dirty = true;
        }

        float origin_px = ConCaretOffset(edit_carets.data(), static_cast<int>(edit_carets.size()), edit_scroll_col, adv_edit);
        float caret_px = ConCaretOffset(edit_carets.data(), static_cast<int>(edit_carets.size()), cur_col, adv_edit) - origin_px;
        int caret_x_i = 0;
        int caret_w_i = -1;
        if (con_state.overstrike) {
            caret_x_i = std::max(0, static_cast<int>(std::lround(caret_px)));
            float cell_w = adv_edit;
            if (cur_col >= 0 && static_cast<size_t>(cur_col + 1) < edit_carets.size()) {
                float cw = edit_carets[static_cast<size_t>(cur_col + 1)] - edit_carets[static_cast<size_t>(cur_col)];
                if (cw > 1.0f) cell_w = cw;
            }
            caret_w_i = std::max(3, static_cast<int>(std::lround(cell_w)));
        } else {
            /* Center the 2dp insert bar on the glyph boundary so it sits in the
             * inter-character gap rather than overlapping the next glyph. */
            float bar_w = 2.0f * dpr;
            caret_x_i = std::max(0, static_cast<int>(std::lround(caret_px - 0.5f * bar_w)));
        }
        bool caret_blink = reduced_motion || (static_cast<int>(now_sec * 2.0) % 2 == 0);
        bool caret_vis = con_state.open && caret_blink;

        if (caret_x_i != last_caret_x_px || caret_w_i != last_caret_w_px ||
            con_state.overstrike != last_caret_overstrike ||
            caret_vis != last_caret_visible) {
            last_caret_x_px = caret_x_i;
            last_caret_w_px = caret_w_i;
            last_caret_overstrike = con_state.overstrike;
            last_caret_visible = caret_vis;
            if (el_con_edit_caret) {
                SetHidden(el_con_edit_caret, !caret_vis);
                el_con_edit_caret->SetClass("overstrike", con_state.overstrike);
                char lbuf[24];
                std::snprintf(lbuf, sizeof(lbuf), "%dpx", caret_x_i);
                el_con_edit_caret->SetProperty("left", lbuf);
                if (caret_w_i > 0) {
                    char wbuf[24];
                    std::snprintf(wbuf, sizeof(wbuf), "%dpx", caret_w_i);
                    el_con_edit_caret->SetProperty("width", wbuf);
                } else {
                    el_con_edit_caret->RemoveProperty("width");
                }
            }
            con_dirty = true;
        }

        bool has_edit_sel = (con_state.sel_start < con_state.sel_end);
        if (has_edit_sel) {
            int s0 = std::max(con_state.sel_start, edit_scroll_col);
            int s1 = std::max(s0, con_state.sel_end);
            float sx0 = ConCaretOffset(edit_carets.data(), static_cast<int>(edit_carets.size()), s0, adv_edit) - origin_px;
            float sx1 = ConCaretOffset(edit_carets.data(), static_cast<int>(edit_carets.size()), s1, adv_edit) - origin_px;
            int sx_i = std::max(0, static_cast<int>(sx0 + 0.5f));
            int sw_i = std::max(3, static_cast<int>(sx1 - sx0 + 0.5f));
            if (!last_edit_sel_vis || sx_i != last_edit_sel_x || sw_i != last_edit_sel_w) {
                last_edit_sel_vis = true;
                last_edit_sel_x = sx_i;
                last_edit_sel_w = sw_i;
                if (el_con_edit_sel) {
                    SetHidden(el_con_edit_sel, false);
                    char lbuf[24], wbuf[24];
                    std::snprintf(lbuf, sizeof(lbuf), "%dpx", sx_i);
                    std::snprintf(wbuf, sizeof(wbuf), "%dpx", sw_i);
                    el_con_edit_sel->SetProperty("left", lbuf);
                    el_con_edit_sel->SetProperty("width", wbuf);
                }
                con_dirty = true;
            }
        } else if (last_edit_sel_vis) {
            last_edit_sel_vis = false;
            SetHidden(el_con_edit_sel, true);
            con_dirty = true;
        }

        /* Keyboard toggle button state */
        bool kb_act = osk_active && osk_serving_console;
        if (kb_act != last_kb_active || kb_btn_hovered != last_kb_hovered) {
            last_kb_active = kb_act;
            last_kb_hovered = kb_btn_hovered;
            if (el_con_kb_btn) {
                el_con_kb_btn->SetClass("active", kb_act);
                el_con_kb_btn->SetClass("hovered", kb_btn_hovered);
            }
            con_dirty = true;
        }

        /* 7. Completion card (auto-clamped to available console panel height!) */
        PublishCompletionCard(panel_h_dp, origin_px, adv_edit);
    }

    void PublishCompletionCard(float panel_h_dp, float edit_origin_px, float adv_edit)
    {
        const float dpr = SafeDpRatio();
        bool show_card = con_state.open && comp_open && !comp_items.empty();
        bool show_footer = false;
        int fit_rows = 0;

        if (show_card) {
            float avail_h_dp = panel_h_dp - 28.0f - 44.0f - 4.0f;
            int max_r = std::min(kConMaxCompletionRows, static_cast<int>(comp_items.size()));
            fit_rows = ConClampCompletionRows(avail_h_dp, true, max_r, show_footer);
            if (fit_rows <= 0) {
                show_card = false;
            }
        }
        comp_visible_rows = fit_rows;

        if (last_comp_card_vis != show_card) {
            last_comp_card_vis = show_card;
            SetHidden(el_con_comp_card, !show_card);
            con_dirty = true;
        }
        if (!show_card) return;

        /* Clamp scroll so selected item is always visible */
        int total_m = static_cast<int>(comp_items.size());
        if (comp_selected < comp_scroll) comp_scroll = comp_selected;
        if (comp_selected >= comp_scroll + fit_rows) comp_scroll = comp_selected - fit_rows + 1;
        comp_scroll = std::clamp(comp_scroll, 0, std::max(0, total_m - fit_rows));

        /* Align horizontally directly above the active token */
        float token_px = ConCaretOffset(edit_carets.data(), static_cast<int>(edit_carets.size()),
                                        std::max(comp_seg.token_start, edit_scroll_col), adv_edit) - edit_origin_px;
        float card_x_dp = 36.0f + (token_px / dpr);
        float max_x_dp = std::max(14.0f, (static_cast<float>(width) / dpr) - 474.0f);
        int card_x_i = static_cast<int>(std::clamp(card_x_dp, 14.0f, max_x_dp) + 0.5f);
        if (card_x_i != last_comp_card_x_dp) {
            last_comp_card_x_dp = card_x_i;
            if (el_con_comp_card) {
                char lbuf[24];
                std::snprintf(lbuf, sizeof(lbuf), "%ddp", card_x_i);
                el_con_comp_card->SetProperty("left", lbuf);
            }
            con_dirty = true;
        }

        for (int r = 0; r < kConMaxCompletionRows; ++r) {
            CachedCompRowDom &cr = comp_rows[r];
            bool row_vis = (r < fit_rows) && (comp_scroll + r < total_m);
            if (cr.visible != row_vis) {
                cr.visible = row_vis;
                SetHidden(cr.row, !row_vis);
                con_dirty = true;
            }
            if (!row_vis) continue;

            int idx = comp_scroll + r;
            const ConCompletionItem &it = comp_items[static_cast<size_t>(idx)];
            bool is_sel = (idx == comp_selected);
            bool is_hov = (idx == comp_hovered);
            if (cr.selected != is_sel || cr.hovered != is_hov) {
                cr.selected = is_sel;
                cr.hovered = is_hov;
                if (cr.row) {
                    cr.row->SetClass("selected", is_sel);
                    cr.row->SetClass("hovered", is_hov);
                }
                con_dirty = true;
            }

            /* Split candidate text into up to 5 alternating normal/highlighted runs */
            std::string parts[5];
            int p_idx = 0;
            bool cur_h = false;
            for (size_t k = 0; k < it.text.size(); ++k) {
                bool h = (k < it.match_mask.size() && it.match_mask[k] != 0);
                if (h != cur_h && p_idx < 4) {
                    ++p_idx;
                    cur_h = h;
                }
                parts[p_idx].push_back(it.text[k]);
            }
            for (int p = 0; p < 5; ++p) {
                if (cr.part_text[p] != parts[p]) {
                    cr.part_text[p] = parts[p];
                    SetElementPlainText(cr.parts[p], parts[p]);
                    con_dirty = true;
                }
            }

            int vcls = 0;
            if (it.value == "<redacted>") vcls = 3;
            else if (it.kind == ConCandidateKind::Arg && !it.value.empty() && it.value.front() == '*') vcls = 2;
            else if (it.value_modified) vcls = 1;

            if (cr.val_text != it.value || cr.val_class != vcls) {
                cr.val_text = it.value;
                cr.val_class = vcls;
                if (cr.val) {
                    SetElementPlainText(cr.val, it.value);
                    cr.val->SetClass("modified", vcls == 1);
                    cr.val->SetClass("active-val", vcls == 2);
                    cr.val->SetClass("redacted", vcls == 3);
                }
                con_dirty = true;
            }
        }

        /* Completion scrollbar (dirty-gated) */
        bool need_csb = (total_m > fit_rows);
        if (need_csb != last_comp_sb_vis) {
            last_comp_sb_vis = need_csb;
            SetHidden(el_con_comp_scroll_track, !need_csb);
            con_dirty = true;
        }
        if (need_csb && el_con_comp_scroll_thumb) {
            float frac = static_cast<float>(comp_scroll) / static_cast<float>(std::max(1, total_m - fit_rows));
            float tp = 0.0f, sp = 100.0f;
            ConComputeThumbPercent(fit_rows, total_m, frac, 12.0f, tp, sp);
            int tp_q = static_cast<int>(tp * 10.0f + 0.5f);
            int sp_q = static_cast<int>(sp * 10.0f + 0.5f);
            if (tp_q != last_comp_sb_top_q || sp_q != last_comp_sb_size_q) {
                last_comp_sb_top_q = tp_q;
                last_comp_sb_size_q = sp_q;
                char tbuf[24], hbuf[24];
                std::snprintf(tbuf, sizeof(tbuf), "%.1f%%", tp);
                std::snprintf(hbuf, sizeof(hbuf), "%.1f%%", sp);
                el_con_comp_scroll_thumb->SetProperty("top", tbuf);
                el_con_comp_scroll_thumb->SetProperty("height", hbuf);
                con_dirty = true;
            }
        }

        /* Metadata footer */
        if (last_comp_footer_vis != show_footer) {
            last_comp_footer_vis = show_footer;
            SetHidden(el_con_comp_footer, !show_footer);
            con_dirty = true;
        }
        if (show_footer && comp_selected >= 0 && comp_selected < total_m) {
            const ConCompletionItem &sel = comp_items[static_cast<size_t>(comp_selected)];
            std::string meta;
            switch (sel.kind) {
            case ConCandidateKind::Cvar:
                meta = "CVar";
                if (!sel.flags_str.empty()) meta += " | " + sel.flags_str;
                if (!sel.def_value.empty()) meta += " | default: " + sel.def_value;
                if (lookup_cvar_desc) {
                    auto desc = lookup_cvar_desc(sel.text);
                    if (!desc.empty()) meta += " - " + desc;
                }
                break;
            case ConCandidateKind::Command:
                meta = "Command";
                if (!sel.description.empty()) meta += " - " + sel.description;
                break;
            case ConCandidateKind::Alias:
                meta = "Alias - User command alias";
                break;
            case ConCandidateKind::Arg:
                meta = "Argument for " + comp_seg.command_name;
                break;
            }
            char cbuf[32];
            std::snprintf(cbuf, sizeof(cbuf), "%s%d/%d",
                          comp_has_fuzzy ? "~ " : "", comp_selected + 1, total_m);
            std::string cnt(cbuf);
            if (meta != last_comp_meta) {
                last_comp_meta = meta;
                SetElementPlainText(el_con_comp_meta, meta);
                con_dirty = true;
            }
            if (cnt != last_comp_count) {
                last_comp_count = cnt;
                SetElementPlainText(el_con_comp_count, cnt);
                con_dirty = true;
            }
        }
    }

    bool OverText(int x, int y) const
    {
        if (osk_active && PointInElement(el_osk_panel, x, y)) return false;
        if (con_state.open) {
            if (sb_dragging || comp_dragging || PointInElement(el_con_sb_track, x, y) ||
                PointInElement(el_con_kb_btn, x, y) ||
                (comp_open && PointInElement(el_con_comp_card, x, y))) return false;
            return PointInElement(el_con_log_vp, x, y) || PointInElement(el_con_edit_trough, x, y);
        }

        // Reuse RmlUi's hover chain unless an overlay consumed the last move.
        auto *hover = menu_has_position && preview_x < 0 ? menu_ctx->GetHoverElement() :
                      menu_ctx->GetElementAtPoint({static_cast<float>(x), static_cast<float>(y)});
        for (auto *el = hover; el; el = el->GetParentNode()) {
            const auto &tag = el->GetTagName();
            if (tag != "input" && tag != "textarea") continue;
            if (el->HasAttribute("disabled") || el->HasAttribute("readonly")) return false;
            const auto type = el->GetAttribute<Rml::String>("type", "text");
            return tag == "textarea" || type == "text" || type == "password" || type == "number";
        }
        return false;
    }

    void ReleasePointers()
    {
        arrow.Release(host);
        ibeam.Release(host);
    }

    /* ========================================================================
     * On-Screen Keyboard Ownership, Layout & Dispatch
     * ======================================================================== */

    Rml::Element *FocusedMenuInput() const
    {
        if (!menu_ctx) return nullptr;
        Rml::Element *el = menu_ctx->GetFocusElement();
        if (!el || el->GetTagName() != "input") return nullptr;
        return el;
    }

    bool IsNintendoLayout() const
    {
        std::string fam = get_prompt_family ? get_prompt_family() : "kbm";
        return fam == "nintendo";
    }

    void EvaluateOskState(bool menu_open, bool refresh_con_state = true)
    {
        last_menu_open = menu_open;
        if (refresh_con_state && host.con_get_state) host.con_get_state(con_state);

        int last_dev = host.get_last_input_device ? host.get_last_input_device() : 0;
        bool ctrl_or_touch = (last_dev == 1 || last_dev == 2);
        bool has_sys_kbd = host.has_screen_keyboard ? host.has_screen_keyboard() : false;

        /* Priority 1: In-game retained console takes OSK ahead of any menu field */
        if (con_state.open) {
            bool want = OskShouldShowForConsole(osk_mode, osk_console_pref, ctrl_or_touch, has_sys_kbd);
            if (want) {
                if (!osk_active || !osk_serving_console) {
                    osk_active = true;
                    osk_serving_console = true;
                    osk_top = false;
                    osk_shift = false;
                    osk_layer = static_cast<int>(OskLayer::Latin);
                    osk_focus.Reset();
                    osk_dirty = true;
                    con_dirty = true;
                }
            } else if (osk_active) {
                osk_active = false;
                osk_serving_console = false;
                osk_dirty = true;
                con_dirty = true;
            }
            return;
        }

        /* Console is closed: reset console-serving flag */
        if (osk_serving_console) {
            osk_serving_console = false;
            osk_active = false;
            osk_dirty = true;
        }

        /* Priority 2: Focused <input> inside an active modern RmlUi menu screen */
        Rml::Element *inp = menu_open ? FocusedMenuInput() : nullptr;
        if (inp != osk_menu_dismissed_el) {
            osk_menu_dismissed_el = nullptr;
        }
        if (!inp || inp == osk_menu_dismissed_el) {
            osk_menu_force_show = false;
            if (osk_active || osk_menu_el != nullptr) {
                osk_active = false;
                osk_menu_el = nullptr;
                osk_dirty = true;
            }
            return;
        }

        bool want = osk_menu_force_show || OskShouldAutoShow(osk_mode, ctrl_or_touch, has_sys_kbd);
        if (!want) {
            if (osk_active) {
                osk_active = false;
                osk_dirty = true;
            }
            osk_menu_el = inp;
            return;
        }

        if (!osk_active || osk_menu_el != inp) {
            osk_menu_el = inp;
            osk_active = true;
            osk_serving_console = false;
            osk_shift = false;
            osk_focus.Reset();

            if (auto *ctrl = dynamic_cast<Rml::ElementFormControlInput *>(inp)) {
                osk_menu_initial_val = ctrl->GetValue();
                int ss = 0, se = 0;
                ctrl->GetSelection(&ss, &se, nullptr);
                if (ss == 0 && se == 0 && !osk_menu_initial_val.empty() && menu_ctx) {
                    menu_ctx->ProcessKeyDown(Rml::Input::KI_END, 0);
                    menu_ctx->ProcessKeyUp(Rml::Input::KI_END, 0);
                }
            } else {
                osk_menu_initial_val.clear();
            }

            std::string type_attr = inp->GetAttribute<Rml::String>("type", "text");
            bool is_num = (type_attr == "number");
            std::string lang = GetCvar("sys_lang", GetCvar("cl_language", "english").c_str());
            osk_layer = OskInitialLayer(lang.c_str(), is_num);
            osk_dirty = true;
        }

        /* Keep OSK clear of the focused field: dock at top if field is in lower half */
        Rml::Vector2f off = inp->GetAbsoluteOffset(Rml::BoxArea::Border);
        Rml::Vector2f sz = inp->GetBox().GetSize(Rml::BoxArea::Border);
        float center_y = off.y + 0.5f * sz.y;
        bool want_top = (height > 0) && (center_y > static_cast<float>(height) * 0.5f);
        if (osk_top != want_top) {
            osk_top = want_top;
            osk_dirty = true;
        }
    }

    void PublishOskDom()
    {
        if (!osk_doc) return;

        if (last_osk_panel_vis != osk_active) {
            last_osk_panel_vis = osk_active;
            SetHidden(el_osk_panel, !osk_active);
            osk_dirty = true;
        }
        if (!osk_active) return;

        if (last_osk_top != osk_top) {
            last_osk_top = osk_top;
            if (el_osk_panel) el_osk_panel->SetClass("osk-top", osk_top);
            osk_dirty = true;
        }

        if (last_osk_con_mode != osk_serving_console) {
            last_osk_con_mode = osk_serving_console;
            SetHidden(el_osk_con_row, !osk_serving_console);
            SetHidden(el_osk_target_badge, !osk_serving_console);
            SetElementPlainText(el_osk_done_label, osk_serving_console ? "RUN" : "DONE");
            int next_l = OskNextLayer(osk_layer, osk_serving_console);
            SetElementPlainText(el_osk_layer_next, OskLayerButtonLabel(next_l));
            osk_focus.Clamp(osk_serving_console);
            osk_dirty = true;
        }

        /* Character grid, layer badge, shift badge & next-layer label */
        if (last_osk_layer != osk_layer || last_osk_shift != osk_shift) {
            last_osk_layer = osk_layer;
            last_osk_shift = osk_shift;
            for (int i = 0; i < kOskCharKeys; ++i) {
                if (el_osk_key_labels[i]) {
                    std::string utf8 = OskEncodeUtf8(OskKeyCodepoint(osk_layer, i, osk_shift));
                    SetElementPlainText(el_osk_key_labels[i], utf8);
                }
            }
            SetElementPlainText(el_osk_layer_badge, OskLayerTitle(osk_layer));
            SetHidden(el_osk_shift_badge, !osk_shift);
            if (el_osk_func[static_cast<int>(OskFuncKey::Shift)]) {
                el_osk_func[static_cast<int>(OskFuncKey::Shift)]->SetClass("osk-active", osk_shift);
            }
            int next_l = OskNextLayer(osk_layer, osk_serving_console);
            SetElementPlainText(el_osk_layer_next, OskLayerButtonLabel(next_l));
            osk_dirty = true;
        }

        /* Focus & hover highlights */
        if (last_osk_focus_r != osk_focus.row || last_osk_focus_c != osk_focus.col) {
            last_osk_focus_r = osk_focus.row;
            last_osk_focus_c = osk_focus.col;
            for (int i = 0; i < kOskCharKeys; ++i) {
                int r = i / kOskCols;
                int c = i % kOskCols;
                if (el_osk_keys[i]) {
                    el_osk_keys[i]->SetClass("osk-focused", osk_focus.row == r && osk_focus.col == c);
                }
            }
            for (int i = 0; i < static_cast<int>(OskFuncKey::Count); ++i) {
                if (el_osk_func[i]) {
                    el_osk_func[i]->SetClass("osk-focused", osk_focus.row == kOskFuncRow && osk_focus.col == i);
                }
            }
            for (int i = 0; i < static_cast<int>(OskConsoleKey::Count); ++i) {
                if (el_osk_con[i]) {
                    el_osk_con[i]->SetClass("osk-focused", osk_serving_console && osk_focus.row == kOskConsoleRow && osk_focus.col == i);
                }
            }
            osk_dirty = true;
        }

        /* Controller family prompt pills on action buttons */
        std::string fam = get_prompt_family ? get_prompt_family() : "kbm";
        if (fam != last_osk_prompt_family) {
            last_osk_prompt_family = fam;
            bool show_gp = (fam != "kbm" && !fam.empty());
            const char *lt = "LT", *rt = "RT", *lb = "LB", *rb = "RB";
            const char *del = "X", *spc = "Y", *done = "MENU", *back = "B Cancel";
            const char *l3 = "L3", *r3 = "R3";
            if (fam == "playstation") {
                lt = "L2"; rt = "R2"; lb = "L1"; rb = "R1";
                del = "Sq"; spc = "Tri"; done = "OPT"; back = "Circle Cancel";
            } else if (fam == "nintendo") {
                lt = "ZL"; rt = "ZR"; lb = "L"; rb = "R";
                del = "Y"; spc = "X"; done = "+"; back = "B Cancel";
            } else if (fam == "deck") {
                lt = "L2"; rt = "R2"; lb = "L1"; rb = "R1";
                del = "X"; spc = "Y"; done = "MENU"; back = "B Cancel";
            }

            auto set_pill = [&](Rml::Element *el, const char *txt) {
                if (!el) return;
                SetHidden(el, !show_gp);
                if (show_gp) SetElementPlainText(el, txt);
            };
            set_pill(el_osk_b_shift, lt);
            set_pill(el_osk_b_layer, rt);
            set_pill(el_osk_b_space, spc);
            set_pill(el_osk_b_left, lb);
            set_pill(el_osk_b_right, rb);
            set_pill(el_osk_b_delete, del);
            set_pill(el_osk_b_done, done);
            set_pill(el_osk_b_complete, l3);
            set_pill(el_osk_b_older, r3);
            SetElementPlainText(el_osk_hint_back, show_gp ? back : "Click or tap keys");
            osk_dirty = true;
        }
    }

    void ApplyOskAction(const std::string &action, int key_index)
    {
        if (!osk_active) return;
        if (host.play_sound) host.play_sound("misc/menu2.wav");

        if (action == "shift") {
            osk_shift = !osk_shift;
            osk_dirty = true;
            return;
        }
        if (action == "layer") {
            osk_layer = OskNextLayer(osk_layer, osk_serving_console);
            osk_shift = false;
            osk_dirty = true;
            return;
        }

        /* Console target */
        if (osk_serving_console) {
            if (host.con_get_state) host.con_get_state(con_state);
            if (action == "key") {
                char32_t cp = OskKeyCodepoint(osk_layer, key_index, osk_shift);
                if (cp >= 32 && cp < 127) {
                    std::string s(1, static_cast<char>(cp));
                    if (host.con_insert_text) host.con_insert_text(s);
                    InvalidateCompletion();
                    if (osk_shift) {
                        osk_shift = false;
                        osk_dirty = true;
                    }
                }
                return;
            }
            if (action == "space") {
                if (host.con_insert_text) host.con_insert_text(" ");
                InvalidateCompletion();
                return;
            }
            if (action == "delete") {
                if (con_state.sel_start < con_state.sel_end && host.con_set_edit) {
                    std::string next = con_state.text.substr(0, static_cast<size_t>(con_state.sel_start)) +
                                       con_state.text.substr(static_cast<size_t>(con_state.sel_end));
                    host.con_set_edit(next, con_state.sel_start, -1);
                } else if (con_state.cursor_pos > 0 && host.con_set_edit) {
                    std::string next = con_state.text;
                    next.erase(static_cast<size_t>(con_state.cursor_pos - 1), 1);
                    host.con_set_edit(next, con_state.cursor_pos - 1, -1);
                }
                InvalidateCompletion();
                return;
            }
            if (action == "left") {
                if (con_state.cursor_pos > 0 && host.con_set_edit) {
                    host.con_set_edit(con_state.text, con_state.cursor_pos - 1, -1);
                }
                con_dirty = true;
                return;
            }
            if (action == "right") {
                if (AcceptGhost()) return;
                if (con_state.cursor_pos < static_cast<int>(con_state.text.size()) && host.con_set_edit) {
                    host.con_set_edit(con_state.text, con_state.cursor_pos + 1, -1);
                }
                con_dirty = true;
                return;
            }
            if (action == "done") {
                if (AcceptOnEnter()) return;
                if (host.con_submit) host.con_submit();
                InvalidateCompletion();
                return;
            }
            if (action == "cancel") {
                if (comp_open) {
                    DismissCompletions();
                } else if (host.con_close) {
                    host.con_close();
                }
                return;
            }
            if (action == "complete") {
                TriggerTabCompletion(1);
                return;
            }
            if (action == "older") {
                if (comp_open) {
                    MoveCompletionSelection(-1);
                } else if (host.con_history_step) {
                    host.con_history_step(-1);
                    InvalidateCompletion();
                }
                return;
            }
            if (action == "newer") {
                if (comp_open) {
                    MoveCompletionSelection(1);
                } else if (host.con_history_step) {
                    host.con_history_step(1);
                    InvalidateCompletion();
                }
                return;
            }
            if (action == "pageup") {
                if (host.con_scroll_by) host.con_scroll_by(-std::max(1, con_state.scroll_lines));
                con_dirty = true;
                return;
            }
            if (action == "pagedown") {
                if (host.con_scroll_by) host.con_scroll_by(std::max(1, con_state.scroll_lines));
                con_dirty = true;
                return;
            }
            return;
        }

        /* Retained menu <input> field target (full Unicode UTF-8!) */
        Rml::Element *inp = FocusedMenuInput();
        if (!inp || !menu_ctx) return;

        if (action == "key") {
            char32_t cp = OskKeyCodepoint(osk_layer, key_index, osk_shift);
            if (cp != 0) {
                std::string utf8 = OskEncodeUtf8(cp);
                if (!utf8.empty()) {
                    menu_ctx->ProcessTextInput(utf8);
                }
                if (osk_shift) {
                    osk_shift = false;
                    osk_dirty = true;
                }
            }
            return;
        }
        if (action == "space") {
            menu_ctx->ProcessTextInput(static_cast<Rml::Character>(' '));
            return;
        }
        if (action == "delete") {
            menu_ctx->ProcessKeyDown(Rml::Input::KI_BACK, 0);
            menu_ctx->ProcessKeyUp(Rml::Input::KI_BACK, 0);
            return;
        }
        if (action == "left") {
            menu_ctx->ProcessKeyDown(Rml::Input::KI_LEFT, 0);
            menu_ctx->ProcessKeyUp(Rml::Input::KI_LEFT, 0);
            return;
        }
        if (action == "right") {
            menu_ctx->ProcessKeyDown(Rml::Input::KI_RIGHT, 0);
            menu_ctx->ProcessKeyUp(Rml::Input::KI_RIGHT, 0);
            return;
        }
        if (action == "done") {
            menu_ctx->ProcessKeyDown(Rml::Input::KI_RETURN, 0);
            menu_ctx->ProcessKeyUp(Rml::Input::KI_RETURN, 0);
            osk_menu_dismissed_el = inp;
            inp->Blur();
            osk_active = false;
            osk_dirty = true;
            return;
        }
        if (action == "cancel") {
            if (auto *ctrl = dynamic_cast<Rml::ElementFormControlInput *>(inp)) {
                ctrl->SetValue(osk_menu_initial_val);
                Rml::Dictionary params;
                params["value"] = osk_menu_initial_val;
                params["linebreak"] = false;
                inp->DispatchEvent(Rml::EventId::Change, params);
            }
            osk_menu_dismissed_el = inp;
            inp->Blur();
            osk_active = false;
            osk_dirty = true;
            return;
        }
    }

    void ActivateFocusedOskKey()
    {
        osk_focus.Clamp(osk_serving_console);
        int ki = osk_focus.CharKeyIndex();
        if (ki >= 0) {
            ApplyOskAction("key", ki);
            return;
        }
        if (osk_focus.row == kOskFuncRow) {
            static const char *const kFnActs[7] = {
                "shift", "layer", "space", "left", "right", "delete", "done"
            };
            ApplyOskAction(kFnActs[std::clamp(osk_focus.col, 0, 6)], -1);
            return;
        }
        if (osk_focus.row == kOskConsoleRow && osk_serving_console) {
            static const char *const kConActs[5] = {
                "complete", "older", "newer", "pageup", "pagedown"
            };
            ApplyOskAction(kConActs[std::clamp(osk_focus.col, 0, 4)], -1);
            return;
        }
    }

    bool HitTestOskKey(int x, int y, int &out_row, int &out_col, bool &out_close) const
    {
        out_row = -1;
        out_col = -1;
        out_close = false;
        if (!osk_active || !PointInElement(el_osk_panel, x, y)) return false;

        if (PointInElement(el_osk_close_btn, x, y)) {
            out_close = true;
            return true;
        }
        for (int i = 0; i < kOskCharKeys; ++i) {
            if (PointInElement(el_osk_keys[i], x, y)) {
                out_row = i / kOskCols;
                out_col = i % kOskCols;
                return true;
            }
        }
        for (int i = 0; i < static_cast<int>(OskFuncKey::Count); ++i) {
            if (PointInElement(el_osk_func[i], x, y)) {
                out_row = kOskFuncRow;
                out_col = i;
                return true;
            }
        }
        if (osk_serving_console) {
            for (int i = 0; i < static_cast<int>(OskConsoleKey::Count); ++i) {
                if (PointInElement(el_osk_con[i], x, y)) {
                    out_row = kOskConsoleRow;
                    out_col = i;
                    return true;
                }
            }
        }
        return true; /* inside panel background */
    }

    void UpdateOskHover(int x, int y)
    {
        int hr = -1, hc = -1;
        bool hclose = false;
        HitTestOskKey(x, y, hr, hc, hclose);
        if (hr == osk_hover_row && hc == osk_hover_col && hclose == osk_hover_close) {
            return;
        }
        osk_hover_row = hr;
        osk_hover_col = hc;
        osk_hover_close = hclose;

        if (el_osk_close_btn) el_osk_close_btn->SetClass("hovered", hclose);
        for (int i = 0; i < kOskCharKeys; ++i) {
            int r = i / kOskCols;
            int c = i % kOskCols;
            if (el_osk_keys[i]) el_osk_keys[i]->SetClass("hovered", hr == r && hc == c);
        }
        for (int i = 0; i < static_cast<int>(OskFuncKey::Count); ++i) {
            if (el_osk_func[i]) el_osk_func[i]->SetClass("hovered", hr == kOskFuncRow && hc == i);
        }
        for (int i = 0; i < static_cast<int>(OskConsoleKey::Count); ++i) {
            if (el_osk_con[i]) el_osk_con[i]->SetClass("hovered", osk_serving_console && hr == kOskConsoleRow && hc == i);
        }
        osk_dirty = true;
    }

    /* Helper: map pointer (x, y) in log viewport to (wrapped_line_idx, col) */
    bool LogPointToCell(int x, int y, int &out_line, int &out_col)
    {
        if (!el_con_log_vp || wrapped_lines.empty()) return false;
        Rml::Vector2f vp_off = el_con_log_vp->GetAbsoluteOffset(Rml::BoxArea::Content);
        Rml::Vector2f vp_sz = el_con_log_vp->GetBox().GetSize(Rml::BoxArea::Content);
        float row_h_px = kConRowHeightDp * SafeDpRatio();
        const int total_w = static_cast<int>(wrapped_lines.size());
        int scrollable = std::max(0, total_w - std::max(1, last_visible_rows));
        float max_back = static_cast<float>(scrollable > 0 ? scrollable : std::max(0, total_w - 1));
        float smooth_back = std::clamp(con_state.smooth_display, 0.0f, max_back);
        int base_back = static_cast<int>(std::floor(smooth_back));
        float frac_rows = smooth_back - static_cast<float>(base_back);

        int slot = ConLogSlotFromY(vp_off.y + vp_sz.y, row_h_px, frac_rows,
                                   static_cast<float>(y), 0, std::max(0, last_visible_rows - 1));
        int line_idx = std::clamp((total_w - 1) - base_back - slot, 0, total_w - 1);
        const WrappedLogLine &wl = wrapped_lines[static_cast<size_t>(line_idx)];

        float rel_x = static_cast<float>(x) - vp_off.x;
        float adv = CharAdvancePx(con_rows[0].segs[0]);
        int col = (adv > 0.5f)
            ? std::clamp(static_cast<int>(std::lround(rel_x / adv)), 0, static_cast<int>(wl.text.size()))
            : 0;
        out_line = line_idx;
        out_col = col;
        return true;
    }

    int EditPointToCol(int x)
    {
        if (!el_con_edit_field) return con_state.cursor_pos;
        const Rml::FontFaceHandle edit_fh = el_con_edit_text ? el_con_edit_text->GetFontFaceHandle() : 0;
        if (edit_carets.size() != cached_edit_text.size() + 1 ||
            (edit_fh != 0 && edit_carets_font_handle != edit_fh)) {
            MeasureCarets(el_con_edit_text, cached_edit_text, edit_carets);
        }
        Rml::Vector2f off = el_con_edit_field->GetAbsoluteOffset(Rml::BoxArea::Content);
        float adv = CharAdvancePx(el_con_edit_text);
        float origin_px = ConCaretOffset(edit_carets.data(), static_cast<int>(edit_carets.size()), edit_scroll_col, adv);
        float target_x = (static_cast<float>(x) - off.x) + origin_px;
        return ConNearestCaret(edit_carets.data(), static_cast<int>(edit_carets.size()),
                               target_x, adv, static_cast<int>(cached_edit_text.size()));
    }

    void SetCaretOnly(int cursor_pos, int sel_anchor)
    {
        if (host.con_set_caret) {
            host.con_set_caret(cursor_pos, sel_anchor);
        } else if (host.con_set_edit) {
            host.con_set_edit(con_state.text, cursor_pos, sel_anchor);
        }
    }
};

RetainedConsoleOsk::RetainedConsoleOsk(const HostCallbacks &host,
                                       BeginEndRenderFn begin_render,
                                       BeginEndRenderFn end_render,
                                       LookupDescFn lookup_cvar_desc,
                                       PromptFamilyFn get_prompt_family)
    : impl_(std::make_unique<Impl>(host, std::move(begin_render), std::move(end_render),
                                   std::move(lookup_cvar_desc), std::move(get_prompt_family)))
{
}

RetainedConsoleOsk::~RetainedConsoleOsk()
{
    Shutdown();
}

void RetainedConsoleOsk::Init(int width, int height, float dp_ratio, Rml::Context *menu_context)
{
    impl_->width = std::max(width, 320);
    impl_->height = std::max(height, 240);
    impl_->dp_ratio = dp_ratio > 0.1f ? dp_ratio : 1.0f;
    impl_->menu_ctx = menu_context;
    impl_->con_doc_failed = false;
    impl_->osk_doc_failed = false;

    impl_->con_ctx = Rml::CreateContext("fntech2_console", Rml::Vector2i(impl_->width, impl_->height));
    if (impl_->con_ctx) {
        impl_->con_ctx->SetDensityIndependentPixelRatio(impl_->dp_ratio);
    }
    impl_->osk_ctx = Rml::CreateContext("fntech2_osk", Rml::Vector2i(impl_->width, impl_->height));
    if (impl_->osk_ctx) {
        impl_->osk_ctx->SetDensityIndependentPixelRatio(impl_->dp_ratio);
    }
    impl_->RefreshAccessibilityFromCvars();
}

void RetainedConsoleOsk::Shutdown()
{
    if (impl_->con_ctx) {
        if (impl_->con_doc) {
            impl_->con_doc->Close();
            impl_->con_doc = nullptr;
        }
        impl_->con_ctx->Update();
        Rml::RemoveContext("fntech2_console");
        impl_->con_ctx = nullptr;
    }
    if (impl_->osk_ctx) {
        if (impl_->osk_doc) {
            impl_->osk_doc->Close();
            impl_->osk_doc = nullptr;
        }
        impl_->osk_ctx->Update();
        Rml::RemoveContext("fntech2_osk");
        impl_->osk_ctx = nullptr;
    }
    impl_->menu_ctx = nullptr;
    impl_->el_con_panel = nullptr;
    impl_->el_con_bg = nullptr;
    impl_->el_con_profile_pill = nullptr;
    impl_->el_con_mode_pill = nullptr;
    impl_->el_con_clock = nullptr;
    impl_->el_con_version = nullptr;
    impl_->el_con_log_vp = nullptr;
    impl_->el_con_log_rows = nullptr;
    impl_->el_con_scroll_pill = nullptr;
    impl_->el_con_sb_track = nullptr;
    impl_->el_con_sb_thumb = nullptr;
    impl_->el_con_status_bar = nullptr;
    impl_->el_con_status_fill = nullptr;
    impl_->el_con_status_text = nullptr;
    impl_->el_con_edit_trough = nullptr;
    impl_->el_con_chevron = nullptr;
    impl_->el_con_edit_field = nullptr;
    impl_->el_con_edit_sel = nullptr;
    impl_->el_con_edit_text = nullptr;
    impl_->el_con_edit_ghost = nullptr;
    impl_->el_con_edit_caret = nullptr;
    impl_->el_con_kb_btn = nullptr;
    impl_->el_con_comp_card = nullptr;
    impl_->el_con_comp_scroll_track = nullptr;
    impl_->el_con_comp_scroll_thumb = nullptr;
    impl_->el_con_comp_footer = nullptr;
    impl_->el_con_comp_meta = nullptr;
    impl_->el_con_comp_count = nullptr;
    impl_->el_con_notify_wrap = nullptr;
    impl_->ReleasePointers();
    for (int i = 0; i < kConMaxNotifyRows; ++i) {
        impl_->el_con_notify[i] = nullptr;
        for (int s = 0; s < kConMaxSegments; ++s) impl_->el_con_notify_segs[i][s] = nullptr;
    }
    for (int i = 0; i < kConMaxRows; ++i) impl_->con_rows[i] = CachedRowDom{};
    for (int i = 0; i < kConMaxCompletionRows; ++i) impl_->comp_rows[i] = CachedCompRowDom{};
    impl_->el_osk_panel = nullptr;
    impl_->el_osk_layer_badge = nullptr;
    impl_->el_osk_shift_badge = nullptr;
    impl_->el_osk_target_badge = nullptr;
    impl_->el_osk_hint_back = nullptr;
    impl_->el_osk_close_btn = nullptr;
    for (int i = 0; i < kOskCharKeys; ++i) {
        impl_->el_osk_keys[i] = nullptr;
        impl_->el_osk_key_labels[i] = nullptr;
    }
    for (int i = 0; i < static_cast<int>(OskFuncKey::Count); ++i) impl_->el_osk_func[i] = nullptr;
    impl_->el_osk_con_row = nullptr;
    for (int i = 0; i < static_cast<int>(OskConsoleKey::Count); ++i) impl_->el_osk_con[i] = nullptr;
    impl_->el_osk_layer_next = nullptr;
    impl_->el_osk_done_label = nullptr;
    impl_->el_osk_b_shift = nullptr;
    impl_->el_osk_b_layer = nullptr;
    impl_->el_osk_b_space = nullptr;
    impl_->el_osk_b_left = nullptr;
    impl_->el_osk_b_right = nullptr;
    impl_->el_osk_b_delete = nullptr;
    impl_->el_osk_b_done = nullptr;
    impl_->el_osk_b_complete = nullptr;
    impl_->el_osk_b_older = nullptr;
    impl_->osk_active = false;
    impl_->osk_serving_console = false;
    impl_->osk_menu_force_show = false;
    impl_->last_menu_open = false;
    impl_->osk_menu_el = nullptr;
    impl_->osk_menu_dismissed_el = nullptr;
    impl_->comp_open = false;
    impl_->comp_items.clear();
    impl_->wrapped_lines.clear();
    impl_->last_log_gen = UINT32_MAX;
    impl_->last_raw_count = 0;
    impl_->last_oldest_seq = 0;
    impl_->last_newest_seq = 0;
    impl_->cached_log_char_adv = 0.0f;
    impl_->cached_edit_char_adv = 0.0f;
    impl_->cached_log_font_handle = 0;
    impl_->cached_edit_font_handle = 0;
    impl_->edit_carets_font_handle = 0;
    impl_->edit_carets.clear();
    impl_->last_caret_x_px = -9999;
    impl_->last_caret_w_px = -1;
    impl_->last_edit_sel_x = -1;
    impl_->last_edit_sel_w = -1;
}

void RetainedConsoleOsk::Resize(int width, int height, float dp_ratio)
{
    int w = std::max(width, 320);
    int h = std::max(height, 240);
    float d = dp_ratio > 0.1f ? dp_ratio : 1.0f;
    if (w == impl_->width && h == impl_->height && std::fabs(d - impl_->dp_ratio) < 1e-3f) {
        return;
    }
    impl_->width = w;
    impl_->height = h;
    if (d != impl_->dp_ratio) impl_->ReleasePointers();
    impl_->dp_ratio = d;
    if (impl_->con_ctx) {
        impl_->con_ctx->SetDimensions(Rml::Vector2i(w, h));
        impl_->con_ctx->SetDensityIndependentPixelRatio(d);
        if (impl_->con_doc) {
            /* Recompute DP-scaled font face handles & box metrics now so the
             * next PublishConsoleDom measures carets and wrapping against the
             * new resolution instead of the stale pre-resize font handle. */
            impl_->con_ctx->Update();
        }
    }
    if (impl_->osk_ctx) {
        impl_->osk_ctx->SetDimensions(Rml::Vector2i(w, h));
        impl_->osk_ctx->SetDensityIndependentPixelRatio(d);
    }
    impl_->last_wrap_cols = -1;
    impl_->last_panel_h_dp = -1.0f;
    impl_->last_comp_card_x_dp = -9999;
    impl_->cached_log_char_adv = 0.0f;
    impl_->cached_edit_char_adv = 0.0f;
    impl_->cached_log_font_handle = 0;
    impl_->cached_edit_font_handle = 0;
    impl_->edit_carets_font_handle = 0;
    impl_->edit_carets.clear();
    impl_->last_caret_x_px = -9999;
    impl_->last_caret_w_px = -1;
    impl_->last_edit_sel_x = -1;
    impl_->last_edit_sel_w = -1;
    impl_->con_dirty = true;
    impl_->osk_dirty = true;
}

void RetainedConsoleOsk::SyncFromCvars()
{
    impl_->RefreshAccessibilityFromCvars();
}

void RetainedConsoleOsk::ReloadTheme()
{
    impl_->ReleasePointers();
    if (impl_->con_doc) {
        ReloadDocumentTheme(impl_->con_doc);
        if (impl_->con_ctx) {
            impl_->con_ctx->Update();
        }
        impl_->last_wrap_cols = -1;
        impl_->cached_log_char_adv = 0.0f;
        impl_->cached_edit_char_adv = 0.0f;
        impl_->cached_log_font_handle = 0;
        impl_->cached_edit_font_handle = 0;
        impl_->edit_carets_font_handle = 0;
        impl_->edit_carets.clear();
        impl_->last_caret_x_px = -9999;
        impl_->last_caret_w_px = -1;
        impl_->last_edit_sel_x = -1;
        impl_->last_edit_sel_w = -1;
        impl_->con_dirty = true;
    }
    if (impl_->osk_doc) {
        ReloadDocumentTheme(impl_->osk_doc);
        impl_->osk_dirty = true;
    }
    impl_->RefreshAccessibilityFromCvars();
}

void RetainedConsoleOsk::OnMenuClosed()
{
    impl_->last_menu_open = false;
    if (!impl_->con_state.open) {
        impl_->preview_x = impl_->preview_y = -1;
        impl_->mouse_x = impl_->mouse_y = -1;
    }
    impl_->osk_menu_force_show = false;
    if (!impl_->osk_serving_console) {
        impl_->osk_active = false;
        impl_->osk_menu_el = nullptr;
        impl_->osk_menu_dismissed_el = nullptr;
        impl_->osk_dirty = true;
    }
}

void RetainedConsoleOsk::Tick(double now_sec, bool menu_open)
{
    impl_->now_sec = now_sec;
    impl_->EvaluateOskState(menu_open);
}

bool RetainedConsoleOsk::RenderConsole()
{
    // HUD ownership lasts one frame. The classic HUD and scoreboards skip RenderHud.
    impl_->notify = impl_->pending_notify;
    impl_->pending_notify = {};
    if (!impl_->con_ctx || impl_->con_doc_failed) return false;
    if (impl_->host.con_get_state) impl_->host.con_get_state(impl_->con_state);

    /* Keep zero idle cost when console is fully closed and no notify lines exist */
    bool show_panel = (impl_->con_state.open || impl_->con_state.current_height > 0.005f);
    impl_->notify_scratch.clear();
    bool has_notify = false;
    if (!show_panel && !impl_->con_state.no_print && !impl_->notify.suppressed) {
        if (impl_->host.con_fill_notify_lines) {
            impl_->host.con_fill_notify_lines(kConMaxNotifyRows, impl_->notify_scratch);
            has_notify = !impl_->notify_scratch.empty();
        } else if (impl_->host.con_get_notify_lines) {
            impl_->notify_scratch = impl_->host.con_get_notify_lines(kConMaxNotifyRows);
            has_notify = !impl_->notify_scratch.empty();
        }
    }
    if (!show_panel && !has_notify) {
        impl_->con_layout_passes = 0;
        if (impl_->last_panel_vis || impl_->last_notify_vis) {
            impl_->PublishConsoleDom(&impl_->notify_scratch);
            if (impl_->con_dirty) {
                impl_->con_ctx->Update();
                impl_->con_dirty = false;
            }
        }
        return true; /* Retained console owns rendering (nothing to draw right now) */
    }

    if (!impl_->EnsureConsoleDoc()) {
        return false; /* Fall back cleanly to classic character console */
    }

    /* Update OSK ownership before laying out console so panel stops above docked OSK */
    impl_->EvaluateOskState(impl_->last_menu_open, false);
    impl_->PublishConsoleDom(&impl_->notify_scratch);

    if (impl_->con_dirty) {
        impl_->con_ctx->Update();
        impl_->con_dirty = false;
        impl_->con_layout_passes = 1;
    } else {
        impl_->con_layout_passes = 0;
    }

    if (impl_->begin_render) impl_->begin_render();
    impl_->con_ctx->Render();
    if (impl_->end_render) impl_->end_render();
    return true;
}

bool RetainedConsoleOsk::IsConsoleActive() const
{
    return impl_->con_ctx != nullptr && !impl_->con_doc_failed && impl_->con_state.open;
}

void RetainedConsoleOsk::OnConsoleOpenStateChanged(bool open)
{
    impl_->con_state.open = open;
    if (!open) {
        impl_->osk_console_pref = 0;
        impl_->InvalidateCompletion();
        impl_->ClearArgumentCache();
        impl_->comp_query_edit.clear();
        impl_->comp_items.clear();
        impl_->comp_seg = {};
        impl_->log_sel_active = false;
        impl_->log_dragging = false;
        impl_->dragging_log_to_edit = false;
        impl_->sb_dragging = false;
        impl_->edit_dragging = false;
        impl_->preview_x = impl_->preview_y = -1;
        if (!impl_->last_menu_open) impl_->mouse_x = impl_->mouse_y = -1;
    } else {
        impl_->InvalidateCompletion();
    }
    impl_->con_dirty = true;
    impl_->osk_dirty = true;
}

bool RetainedConsoleOsk::OnConsoleKeyEvent(int rml_key, int modifiers, bool down, GamepadButton pad_btn)
{
    if (!down) return false;
    if (impl_->host.con_get_state) impl_->host.con_get_state(impl_->con_state);

    const bool shift = (modifiers & Rml::Input::KM_SHIFT) != 0;
    const bool ctrl = (modifiers & Rml::Input::KM_CTRL) != 0;

    /* Gamepad fallback when console is open without OSK */
    if (pad_btn != GamepadButton::None) {
        bool nintendo = impl_->IsNintendoLayout();
        bool is_back = nintendo ? (pad_btn == GamepadButton::South) : (pad_btn == GamepadButton::East);
        if (is_back || pad_btn == GamepadButton::Back) {
            if (OnConsoleEscape()) return true;
            if (impl_->host.con_close) impl_->host.con_close();
            return true;
        }
        if (pad_btn == GamepadButton::DpadUp) {
            if (impl_->comp_open) impl_->MoveCompletionSelection(-1);
            else if (impl_->host.con_scroll_by) impl_->host.con_scroll_by(-impl_->con_state.scroll_lines);
            return true;
        }
        if (pad_btn == GamepadButton::DpadDown) {
            if (impl_->comp_open) impl_->MoveCompletionSelection(1);
            else if (impl_->host.con_scroll_by) impl_->host.con_scroll_by(impl_->con_state.scroll_lines);
            return true;
        }
        if (pad_btn == GamepadButton::LeftStickClick) {
            impl_->TriggerTabCompletion(1);
            return true;
        }
        if (pad_btn == GamepadButton::Start) {
            impl_->osk_console_pref = 1;
            impl_->osk_dirty = true;
            return true;
        }
        return true;
    }

    /* Ctrl+C copies scrollback selection first if one is active */
    if (ctrl && rml_key == Rml::Input::KI_C && impl_->log_sel_active) {
        std::string copied = impl_->ExtractLogSelectionText();
        if (!copied.empty() && impl_->host.set_clipboard) {
            impl_->host.set_clipboard(copied);
            return true;
        }
    }

    if (!impl_->con_state.completion_popup || impl_->con_doc_failed) {
        impl_->InvalidateCompletion();
        return false; // the classic prompt owns Tab when the popup is disabled
    }
    if (rml_key == Rml::Input::KI_SPACE && ctrl) {
        impl_->RebuildCompletions(true);
        return true;
    }
    if (rml_key == Rml::Input::KI_TAB) {
        impl_->TriggerTabCompletion(shift ? -1 : 1);
        return true;
    }
    if (rml_key == Rml::Input::KI_RIGHT && !shift && !ctrl && !(modifiers & Rml::Input::KM_ALT))
        return impl_->AcceptGhost();
    if (rml_key == Rml::Input::KI_RETURN || rml_key == Rml::Input::KI_NUMPADENTER)
        return !ctrl && impl_->AcceptOnEnter();

    if (rml_key == Rml::Input::KI_UP || rml_key == Rml::Input::KI_DOWN ||
        rml_key == Rml::Input::KI_PRIOR || rml_key == Rml::Input::KI_NEXT)
        impl_->RebuildCompletions(false);
    if (impl_->comp_open) {
        if (rml_key == Rml::Input::KI_UP && !ctrl) {
            impl_->MoveCompletionSelection(-1);
            return true;
        }
        if (rml_key == Rml::Input::KI_DOWN && !ctrl) {
            impl_->MoveCompletionSelection(1);
            return true;
        }
        if (rml_key == Rml::Input::KI_PRIOR) {
            impl_->MoveCompletionSelection(-std::max(1, impl_->comp_visible_rows));
            return true;
        }
        if (rml_key == Rml::Input::KI_NEXT) {
            impl_->MoveCompletionSelection(std::max(1, impl_->comp_visible_rows));
            return true;
        }
    }

    /* Any editing or history-navigation key clears dismissed flag so popup refreshes cleanly */
    if (rml_key == Rml::Input::KI_BACK || rml_key == Rml::Input::KI_DELETE ||
        rml_key == Rml::Input::KI_UP || rml_key == Rml::Input::KI_DOWN ||
        (ctrl && (rml_key == Rml::Input::KI_V || rml_key == Rml::Input::KI_X ||
                  rml_key == Rml::Input::KI_P || rml_key == Rml::Input::KI_N ||
                  rml_key == Rml::Input::KI_R || rml_key == Rml::Input::KI_S))) {
        impl_->InvalidateCompletion();
    }

    return false;
}

void RetainedConsoleOsk::OnConsoleCharEvent(uint32_t codepoint)
{
    (void)codepoint;
    impl_->InvalidateCompletion();
    impl_->log_sel_active = false;
}

bool RetainedConsoleOsk::OnConsoleEscape()
{
    if (impl_->comp_open) {
        impl_->DismissCompletions();
        return true;
    }
    return false;
}

void RetainedConsoleOsk::OnConsoleMouseMove(int x, int y)
{
    impl_->preview_x = impl_->preview_y = -1;
    impl_->menu_has_position = false;
    impl_->mouse_x = x;
    impl_->mouse_y = y;

    if (impl_->osk_active) {
        impl_->UpdateOskHover(x, y);
    }

    if (!impl_->con_doc || !impl_->con_state.open) return;

    /* Active scrollbar drag */
    if (impl_->comp_dragging) {
        impl_->ScrollCompletionTo(y);
        return;
    }
    if (impl_->sb_dragging && impl_->el_con_sb_track && impl_->host.con_scroll_to_frac) {
        Rml::Vector2f off = impl_->el_con_sb_track->GetAbsoluteOffset(Rml::BoxArea::Border);
        Rml::Vector2f sz = impl_->el_con_sb_track->GetBox().GetSize(Rml::BoxArea::Border);
        float frac = (sz.y > 1.0f) ? std::clamp((static_cast<float>(y) - off.y) / sz.y, 0.0f, 1.0f) : 1.0f;
        impl_->host.con_scroll_to_frac(frac, impl_->last_visible_rows);
        impl_->con_dirty = true;
        return;
    }

    /* Active edit-line drag selection */
    if (impl_->edit_dragging) {
        int col = impl_->EditPointToCol(x);
        impl_->SetCaretOnly(col, impl_->edit_drag_anchor);
        impl_->con_dirty = true;
        return;
    }

    /* Active log selection drag */
    if (impl_->log_dragging) {
        int li = 0, col = 0;
        if (impl_->LogPointToCell(x, y, li, col)) {
            impl_->log_sel_end_line = li;
            impl_->log_sel_end_col = col;
            impl_->log_sel_active = true;
            impl_->con_dirty = true;
        }
        return;
    }

    /* Hover states */
    bool over_sb = PointInElement(impl_->el_con_sb_track, x, y);
    if (over_sb != impl_->sb_hovered) {
        impl_->sb_hovered = over_sb;
        impl_->con_dirty = true;
    }

    bool over_kb = PointInElement(impl_->el_con_kb_btn, x, y);
    if (over_kb != impl_->kb_btn_hovered) {
        impl_->kb_btn_hovered = over_kb;
        impl_->con_dirty = true;
    }

    int new_hov = -1;
    if (impl_->comp_open && PointInElement(impl_->el_con_comp_card, x, y)) {
        for (int r = 0; r < impl_->comp_visible_rows; ++r) {
            if (PointInElement(impl_->comp_rows[r].row, x, y)) {
                new_hov = impl_->comp_scroll + r;
                break;
            }
        }
    }
    if (new_hov != impl_->comp_hovered) {
        impl_->comp_hovered = new_hov;
        impl_->con_dirty = true;
    }
}

void RetainedConsoleOsk::OnConsoleMouseLeave()
{
    impl_->preview_x = impl_->preview_y = -1;
    impl_->mouse_x = impl_->mouse_y = -1;
    impl_->sb_hovered = false;
    impl_->kb_btn_hovered = false;
    impl_->comp_hovered = -1;
    impl_->UpdateOskHover(-1, -1);
    impl_->con_dirty = true;
}

bool RetainedConsoleOsk::OnConsoleMouseButton(int button, bool down)
{
    if (!impl_->con_doc || !impl_->con_state.open) return false;

    if (!down) {
        if (button == 0) {
            if (impl_->dragging_log_to_edit) {
                impl_->dragging_log_to_edit = false;
                if (PointInElement(impl_->el_con_edit_trough, impl_->mouse_x, impl_->mouse_y)) {
                    std::string txt = impl_->ExtractLogSelectionText();
                    if (!txt.empty() && impl_->host.con_insert_text) {
                        int col = impl_->EditPointToCol(impl_->mouse_x);
                        impl_->SetCaretOnly(col, -1);
                        impl_->host.con_insert_text(txt);
                        impl_->InvalidateCompletion();
                    }
                } else {
                    impl_->log_sel_active = false;
                }
            }
            impl_->comp_dragging = false;
            impl_->sb_dragging = false;
            impl_->edit_dragging = false;
            impl_->log_dragging = false;
            impl_->con_dirty = true;
        }
        return true;
    }

    /* Middle click pastes clipboard */
    if (button == 2) {
        if (impl_->host.con_paste) impl_->host.con_paste();
        impl_->InvalidateCompletion();
        return true;
    }

    if (button != 0) return true;

    const int x = impl_->mouse_x;
    const int y = impl_->mouse_y;

    /* 1. Keyboard toggle button on trailing end of edit line */
    if (PointInElement(impl_->el_con_kb_btn, x, y)) {
        bool currently_shown = impl_->osk_active && impl_->osk_serving_console;
        impl_->osk_console_pref = currently_shown ? -1 : 1;
        impl_->EvaluateOskState(impl_->last_menu_open);
        impl_->con_dirty = true;
        impl_->osk_dirty = true;
        return true;
    }

    /* 2. Floating completion card */
    if (impl_->comp_open && PointInElement(impl_->el_con_comp_card, x, y)) {
        if (impl_->host.con_get_state) impl_->host.con_get_state(impl_->con_state);
        if (impl_->con_state.text != impl_->comp_query_edit ||
            impl_->con_state.cursor_pos != impl_->comp_query_cursor) {
            impl_->RebuildCompletions(false);
            return true;
        }
        if (PointInElement(impl_->el_con_comp_scroll_track, x, y)) {
            impl_->comp_dragging = true;
            impl_->ScrollCompletionTo(y);
            return true;
        }
        for (int r = 0; r < impl_->comp_visible_rows; ++r) {
            if (PointInElement(impl_->comp_rows[r].row, x, y)) {
                int idx = impl_->comp_scroll + r;
                if (idx >= 0 && idx < static_cast<int>(impl_->comp_items.size())) {
                    impl_->comp_selected = idx;
                    impl_->ApplyCompletionText(impl_->comp_items[static_cast<size_t>(idx)].text,
                                               COMPLETION_ACCEPT);
                }
                return true;
            }
        }
        return true;
    }

    if (impl_->comp_open) impl_->DismissCompletions();

    /* 3. Scrollbar track / thumb */
    if (PointInElement(impl_->el_con_sb_track, x, y)) {
        impl_->sb_dragging = true;
        if (impl_->host.con_scroll_to_frac) {
            Rml::Vector2f off = impl_->el_con_sb_track->GetAbsoluteOffset(Rml::BoxArea::Border);
            Rml::Vector2f sz = impl_->el_con_sb_track->GetBox().GetSize(Rml::BoxArea::Border);
            float frac = (sz.y > 1.0f) ? std::clamp((static_cast<float>(y) - off.y) / sz.y, 0.0f, 1.0f) : 1.0f;
            impl_->host.con_scroll_to_frac(frac, impl_->last_visible_rows);
        }
        impl_->con_dirty = true;
        return true;
    }

    /* 4. Edit line trough: place caret & begin drag-select */
    if (PointInElement(impl_->el_con_edit_trough, x, y)) {
        impl_->log_sel_active = false;
        int col = impl_->EditPointToCol(x);
        impl_->edit_drag_anchor = col;
        impl_->edit_dragging = true;
        impl_->SetCaretOnly(col, -1);
        impl_->con_dirty = true;
        return true;
    }

    /* 5. Log viewport: begin drag-to-edit-line (if inside selection) or new log selection */
    if (PointInElement(impl_->el_con_log_vp, x, y)) {
        int li = 0, col = 0;
        if (impl_->LogPointToCell(x, y, li, col)) {
            if (impl_->IsPointInsideLogSelection(li, col)) {
                impl_->dragging_log_to_edit = true;
            } else {
                impl_->log_sel_anchor_line = li;
                impl_->log_sel_anchor_col = col;
                impl_->log_sel_end_line = li;
                impl_->log_sel_end_col = col;
                impl_->log_sel_active = true;
                impl_->log_dragging = true;
            }
            impl_->con_dirty = true;
        }
        return true;
    }

    /* 6. Click below the console panel (and not inside OSK) closes the console */
    if (!PointInElement(impl_->el_con_panel, x, y) && !IsPointerOverOsk()) {
        if (impl_->host.con_close) impl_->host.con_close();
        return true;
    }

    return true;
}

bool RetainedConsoleOsk::OnConsoleMouseWheel(float delta_y)
{
    if (!impl_->con_state.open) return false;

    /* Wheel over completion card scrolls completion matches */
    if (impl_->comp_open && PointInElement(impl_->el_con_comp_card, impl_->mouse_x, impl_->mouse_y)) {
        int dir = (delta_y < 0.0f) ? -1 : 1;
        impl_->MoveCompletionSelection(dir);
        return true;
    }

    int step = std::max(1, impl_->con_state.scroll_lines);
    if (impl_->host.con_scroll_by) {
        impl_->host.con_scroll_by(delta_y < 0.0f ? -step : step);
    }
    impl_->con_dirty = true;
    return true;
}

void RetainedConsoleOsk::ConsolePointerTest(int x, int y, bool has_drag, int end_x, int end_y)
{
    // Static previews are render-only. They never move the live pointer or caret.
    impl_->preview_x = x;
    impl_->preview_y = y;
    if (x < 0 || y < 0 || !has_drag) return;
    if (!impl_->EnsureConsoleDoc()) return;
    if (impl_->host.con_get_state) impl_->host.con_get_state(impl_->con_state);
    impl_->PublishConsoleDom();
    impl_->con_ctx->Update();
    impl_->con_dirty = false;

    OnConsoleMouseMove(x, y);
    OnConsoleMouseButton(0, true);
    OnConsoleMouseMove(end_x, end_y);
    OnConsoleMouseButton(0, false);
    impl_->preview_x = end_x;
    impl_->preview_y = end_y;
    impl_->con_dirty = true;
}

std::string RetainedConsoleOsk::FormatConsoleReport() const
{
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "CONSOLE retained=%d open=%d height=%.3f wrapped=%zu scroll=%d "
                  "completion_open=%d completion_count=%zu ghost=\"%s\" osk=%d sel=%d",
                  (impl_->con_ctx && !impl_->con_doc_failed) ? 1 : 0,
                  impl_->con_state.open ? 1 : 0,
                  impl_->con_state.current_height,
                  impl_->wrapped_lines.size(),
                  impl_->con_state.display_line,
                  impl_->comp_open ? 1 : 0,
                  impl_->comp_items.size(),
                  impl_->comp_ghost_suffix.c_str(),
                  (impl_->osk_active && impl_->osk_serving_console) ? 1 : 0,
                  impl_->log_sel_active ? 1 : 0);
    return std::string(buf);
}

void RetainedConsoleOsk::RenderOsk(bool menu_open)
{
    if (!impl_->osk_ctx || impl_->osk_doc_failed) return;
    impl_->EvaluateOskState(menu_open);

    if (!impl_->osk_active) {
        impl_->osk_layout_passes = 0;
        if (impl_->last_osk_panel_vis && impl_->osk_doc) {
            impl_->PublishOskDom();
            if (impl_->osk_dirty) {
                impl_->osk_ctx->Update();
                impl_->osk_dirty = false;
            }
        }
        return;
    }

    if (!impl_->EnsureOskDoc()) return;
    impl_->PublishOskDom();

    if (impl_->osk_dirty) {
        impl_->osk_ctx->Update();
        impl_->osk_dirty = false;
        impl_->osk_layout_passes = 1;
    } else {
        impl_->osk_layout_passes = 0;
    }

    if (impl_->begin_render) impl_->begin_render();
    impl_->osk_ctx->Render();
    if (impl_->end_render) impl_->end_render();
}

bool RetainedConsoleOsk::RenderPointer(bool menu_open, bool in_window, const ResolvedThemeTokens &theme)
{
    if (!menu_open && !IsConsoleActive()) return false;
    const bool preview = impl_->preview_x >= 0 && impl_->preview_y >= 0;
    if (!in_window && !preview) return false;
    const int x = preview ? impl_->preview_x : impl_->mouse_x;
    const int y = preview ? impl_->preview_y : impl_->mouse_y;
    if (x < 0 || y < 0 || x >= impl_->width || y >= impl_->height) return false;
    const auto &host = impl_->host;
    if (!host.compile_geometry || !host.render_geometry || !host.release_geometry ||
        !host.create_texture || !host.release_texture) return false;

    const bool text = impl_->OverText(x, y);
    auto &sprite = text ? impl_->ibeam : impl_->arrow;
    if (!sprite.geometry && !sprite.Build(host, text, std::clamp(impl_->dp_ratio, 1.f, 3.f), impl_->high_contrast, theme))
        return false;
    host.render_geometry(sprite.geometry, static_cast<float>(x), static_cast<float>(y), nullptr, sprite.texture, true, nullptr);
    return true;
}

bool RetainedConsoleOsk::IsOskActive() const
{
    return impl_->osk_active;
}

bool RetainedConsoleOsk::IsOskServingConsole() const
{
    return impl_->osk_active && impl_->osk_serving_console;
}

bool RetainedConsoleOsk::IsPointerOverOsk() const
{
    return impl_->osk_active && PointInElement(impl_->el_osk_panel, impl_->mouse_x, impl_->mouse_y);
}

bool RetainedConsoleOsk::OnOskMouseMove(int x, int y)
{
    impl_->preview_x = impl_->preview_y = -1;
    impl_->mouse_x = x;
    impl_->mouse_y = y;
    if (impl_->osk_active) impl_->UpdateOskHover(x, y);
    const bool over_keyboard = IsPointerOverOsk();
    impl_->menu_has_position = !over_keyboard;
    return over_keyboard;
}

bool RetainedConsoleOsk::OnOskMouseButton(int button, bool down)
{
    if (!impl_->osk_active || !IsPointerOverOsk()) return false;
    if (button != 0 || !down) {
        if (!down && button == 0) {
            impl_->comp_dragging = false;
            impl_->sb_dragging = false;
            impl_->edit_dragging = false;
            impl_->log_dragging = false;
            impl_->dragging_log_to_edit = false;
        }
        return true;
    }

    int hr = -1, hc = -1;
    bool hclose = false;
    if (!impl_->HitTestOskKey(impl_->mouse_x, impl_->mouse_y, hr, hc, hclose)) {
        return false;
    }
    if (hclose) {
        if (impl_->osk_serving_console) {
            impl_->osk_console_pref = -1;
            impl_->EvaluateOskState(impl_->last_menu_open);
            impl_->con_dirty = true;
            impl_->osk_dirty = true;
        } else {
            impl_->ApplyOskAction("cancel", -1);
        }
        return true;
    }
    if (hr >= 0 && hc >= 0) {
        impl_->osk_focus.row = hr;
        impl_->osk_focus.col = hc;
        impl_->osk_dirty = true;
        impl_->ActivateFocusedOskKey();
    }
    return true;
}

bool RetainedConsoleOsk::OnOskMouseWheel(float delta_y)
{
    (void)delta_y;
    return IsPointerOverOsk();
}

bool RetainedConsoleOsk::OnOskGamepadKey(GamepadButton pad_btn, bool down)
{
    if (!impl_->osk_active || pad_btn == GamepadButton::None) return false;
    if (!down) return true; /* Swallow release too so it never leaks to game/menu */

    const bool nintendo = impl_->IsNintendoLayout();
    const GamepadButton confirm_btn = nintendo ? GamepadButton::East : GamepadButton::South;
    const GamepadButton back_btn = nintendo ? GamepadButton::South : GamepadButton::East;

    if (pad_btn == GamepadButton::DpadUp) {
        impl_->osk_focus.Move(-1, 0, impl_->osk_serving_console);
        impl_->osk_dirty = true;
        return true;
    }
    if (pad_btn == GamepadButton::DpadDown) {
        impl_->osk_focus.Move(1, 0, impl_->osk_serving_console);
        impl_->osk_dirty = true;
        return true;
    }
    if (pad_btn == GamepadButton::DpadLeft) {
        impl_->osk_focus.Move(0, -1, impl_->osk_serving_console);
        impl_->osk_dirty = true;
        return true;
    }
    if (pad_btn == GamepadButton::DpadRight) {
        impl_->osk_focus.Move(0, 1, impl_->osk_serving_console);
        impl_->osk_dirty = true;
        return true;
    }
    if (pad_btn == confirm_btn) {
        impl_->ActivateFocusedOskKey();
        return true;
    }
    if (pad_btn == back_btn || pad_btn == GamepadButton::Back) {
        impl_->ApplyOskAction("cancel", -1);
        return true;
    }
    if (pad_btn == GamepadButton::West) {
        impl_->ApplyOskAction("delete", -1);
        return true;
    }
    if (pad_btn == GamepadButton::North) {
        impl_->ApplyOskAction("space", -1);
        return true;
    }
    if (pad_btn == GamepadButton::LeftShoulder) {
        impl_->ApplyOskAction("left", -1);
        return true;
    }
    if (pad_btn == GamepadButton::RightShoulder) {
        impl_->ApplyOskAction("right", -1);
        return true;
    }
    if (pad_btn == GamepadButton::LeftTrigger) {
        impl_->ApplyOskAction("shift", -1);
        return true;
    }
    if (pad_btn == GamepadButton::RightTrigger) {
        impl_->ApplyOskAction("layer", -1);
        return true;
    }
    if (pad_btn == GamepadButton::Start) {
        impl_->ApplyOskAction("done", -1);
        return true;
    }
    if (impl_->osk_serving_console && pad_btn == GamepadButton::LeftStickClick) {
        impl_->ApplyOskAction("complete", -1);
        return true;
    }
    if (impl_->osk_serving_console && pad_btn == GamepadButton::RightStickClick) {
        impl_->ApplyOskAction("older", -1);
        return true;
    }
    return true;
}

std::string RetainedConsoleOsk::ExecOskCommand(const std::string &verb, int arg_index)
{
    std::string v;
    for (unsigned char c : verb) {
        v.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : static_cast<char>(c));
    }

    impl_->EvaluateOskState(impl_->last_menu_open);

    if (v == "show") {
        if (impl_->con_state.open) {
            impl_->osk_console_pref = 1;
            impl_->EvaluateOskState(impl_->last_menu_open);
            impl_->EnsureOskDoc();
            impl_->PublishOskDom();
        } else if (impl_->FocusedMenuInput()) {
            impl_->osk_menu_force_show = true;
            impl_->osk_menu_dismissed_el = nullptr;
            impl_->EvaluateOskState(true);
            impl_->EnsureOskDoc();
            impl_->PublishOskDom();
        }
        v = "report";
    } else if (v == "hide") {
        if (impl_->con_state.open) {
            impl_->osk_console_pref = -1;
            impl_->EvaluateOskState(impl_->last_menu_open);
        } else if (impl_->osk_active) {
            impl_->ApplyOskAction("cancel", -1);
        }
        v = "report";
    } else if (v == "toggle") {
        if (impl_->con_state.open) {
            impl_->osk_console_pref = (impl_->osk_active && impl_->osk_serving_console) ? -1 : 1;
            impl_->EvaluateOskState(impl_->last_menu_open);
            if (impl_->osk_active) {
                impl_->EnsureOskDoc();
                impl_->PublishOskDom();
            }
        }
        v = "report";
    }

    if (v == "report") {
        std::string focus = impl_->osk_active ? impl_->osk_focus.FocusId(impl_->osk_serving_console) : "";
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "ON_SCREEN_KEYBOARD shown=%d layer=%d shift=%d edit=%d top=%d console=%d focus=%s",
                      impl_->osk_active ? 1 : 0,
                      impl_->osk_layer,
                      impl_->osk_shift ? 1 : 0,
                      (!impl_->osk_serving_console && impl_->FocusedMenuInput()) ? 1 : 0,
                      impl_->osk_top ? 1 : 0,
                      (impl_->osk_active && impl_->osk_serving_console) ? 1 : 0,
                      focus.c_str());
        return std::string(buf);
    }

    if (impl_->osk_active) {
        if (v == "key" && arg_index >= 0 && arg_index < kOskCharKeys) {
            impl_->ApplyOskAction("key", arg_index);
            return {};
        }
        static const char *const kVerbs[] = {
            "shift", "layer", "space", "left", "right", "delete", "done", "cancel",
            "complete", "older", "newer", "pageup", "pagedown"
        };
        for (const char *known : kVerbs) {
            if (v == known) {
                impl_->ApplyOskAction(v, -1);
                return {};
            }
        }
    }

    return "Usage: ui_osk report | show | hide | toggle | key <0-43> | shift | layer | space | left | right | delete | done | cancel | complete | older | newer | pageup | pagedown";
}

uint32_t RetainedConsoleOsk::ConsoleLayoutPasses() const
{
    return impl_->con_layout_passes;
}

uint32_t RetainedConsoleOsk::OskLayoutPasses() const
{
    return impl_->osk_layout_passes;
}

void RetainedConsoleOsk::SetHudNotifyInsets(int left_dp, int top_dp, bool suppress)
{
    impl_->pending_notify = { std::max(8, left_dp), std::max(6, top_dp), suppress };
}

} // namespace fntech2::ui
