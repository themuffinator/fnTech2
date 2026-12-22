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
#include "common/aspect.h"
#include "common/online_provider_api.h"

#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/StyleSheetContainer.h>
#include <RmlUi/Core/Transform.h>
#include <RmlUi/Core/TransformPrimitive.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fntech2::ui {

namespace {

std::string ToUpperAscii(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>((c >= 'a' && c <= 'z') ? (c - ('a' - 'A')) : c));
    }
    return out;
}

} // namespace

presets_host_t RmlRuntime::Impl::MakePresetsHost()
{
    presets_host_t ph{};
    ph.user = this;
    ph.get_cvar = [](const char *name, void *u) -> const char * {
        auto *self = static_cast<Impl *>(u);
        static thread_local std::string scratch;
        scratch = self->host.get_cvar ? self->host.get_cvar(name) : "";
        return scratch.c_str();
    };
    ph.set_cvar = [](const char *name, const char *val, void *u) {
        auto *self = static_cast<Impl *>(u);
        if (self->host.set_cvar) self->host.set_cvar(name, val);
    };
    ph.exec_cmd = [](const char *cmd, void *u) {
        auto *self = static_cast<Impl *>(u);
        if (self->host.exec_cmd) self->host.exec_cmd(cmd);
    };
    ph.get_profile_key = [](void *u) -> const char * {
        auto *self = static_cast<Impl *>(u);
        return self->profile_key.c_str();
    };
    ph.vulkan_compiled = [](void *u) -> bool {
        auto *self = static_cast<Impl *>(u);
        return self->host.vulkan_compiled ? self->host.vulkan_compiled() : false;
    };
    return ph;
}

presets_host_t RmlRuntime::Impl::MakeEffectivePresetsHost()
{
    presets_host_t ph = MakePresetsHost();
    ph.get_cvar = [](const char *name, void *u) -> const char * {
        auto *self = static_cast<Impl *>(u);
        static thread_local std::string scratch;
        scratch = self->EffectiveCvar(name ? name : "", "");
        return scratch.c_str();
    };
    return ph;
}

std::string RmlRuntime::Impl::GetCvar(const char *name, const char *fallback) const
{
    if (!host.get_cvar) return fallback;
    std::string v = host.get_cvar(name);
    return v.empty() ? std::string(fallback) : v;
}

std::string RmlRuntime::Impl::EffectiveCvar(const char *name, const char *fallback) const
{
    if (name && *name) {
        for (size_t i = 0; i < tx.count; ++i) {
            if (EqualsIcase(tx.entries[i].cvar_name, name))
                return tx.entries[i].new_value;
        }
    }
    return GetCvar(name, fallback);
}

void RmlRuntime::Impl::SetCvar(const char *name, const char *val)
{
    if (host.set_cvar) host.set_cvar(name, val);
}

    class AnimationEndCleaner final : public Rml::EventListener {
    public:
        void ProcessEvent(Rml::Event &ev) override
        {
            Rml::Element *target = ev.GetTargetElement();
            if (!target) return;
            Rml::String prop = ev.GetParameter<Rml::String>("property", "");
            if (prop == "transform") {
                target->RemoveProperty(Rml::PropertyId::Transform);
            } else if (prop == "opacity") {
                target->RemoveProperty(Rml::PropertyId::Opacity);
            }
        }
    };

void RmlRuntime::Impl::PlayMenuSound(const char *sound)
{
    if (host.play_sound && sound && sound[0]) {
        host.play_sound(sound);
    }
}

void RmlRuntime::Impl::AnimateEntrance(Rml::Element *el, float dx_dp, float dy_dp,
                                       float start_scale, float start_opacity,
                                       float duration_sec, float delay_sec)
{
    if (!el) return;
    if (reduced_motion || duration_sec <= 0.0f) {
        el->RemoveProperty(Rml::PropertyId::Opacity);
        el->RemoveProperty(Rml::PropertyId::Transform);
        return;
    }

    const Rml::Tween ease(Rml::Tween::Cubic, Rml::Tween::Out);
    if (!anim_end_listener) {
        anim_end_listener = std::make_unique<AnimationEndCleaner>();
    }
    if (anim_cleaners_bound.insert(el).second) {
        el->AddEventListener(Rml::EventId::Animationend, anim_end_listener.get());
    }
    if (start_opacity < 0.999f) {
        Rml::Property op_start(std::clamp(start_opacity, 0.0f, 1.0f), Rml::Unit::NUMBER);
        Rml::Property op_end(1.0f, Rml::Unit::NUMBER);
        el->Animate(Rml::PropertyId::Opacity, op_end, duration_sec, ease, 1, false, delay_sec, &op_start);
    }

    const bool has_move = (std::fabs(dx_dp) > 0.01f || std::fabs(dy_dp) > 0.01f);
    const bool has_scale = (std::fabs(start_scale - 1.0f) > 0.001f);
    if (has_move || has_scale) {
        Rml::Transform::PrimitiveList p_start;
        Rml::Transform::PrimitiveList p_end;
        if (has_move) {
            p_start.emplace_back(Rml::Transforms::Translate2D(dx_dp, dy_dp, Rml::Unit::DP));
            p_end.emplace_back(Rml::Transforms::Translate2D(0.0f, 0.0f, Rml::Unit::DP));
        }
        if (has_scale) {
            p_start.emplace_back(Rml::Transforms::Scale2D(start_scale, start_scale));
            p_end.emplace_back(Rml::Transforms::Scale2D(1.0f, 1.0f));
        }
        Rml::Property xf_start = Rml::Transform::MakeProperty(std::move(p_start));
        Rml::Property xf_end = Rml::Transform::MakeProperty(std::move(p_end));
        el->Animate(Rml::PropertyId::Transform, xf_end, duration_sec, ease, 1, false, delay_sec, &xf_start);
    }
}

void RmlRuntime::Impl::TriggerScreenEntrance(Rml::ElementDocument *doc, const std::string &screen, bool is_back)
{
    if (!doc) return;
    auto it = shell_slots.find(screen);
    if (it == shell_slots.end()) return;
    const ShellDomSlots &sh = it->second;

    /* Single-quad childless #shell-scrim leaf fades opacity in O(1) (4 vertices, zero
     * child geometry recompilation), keeping warm-open under 1 ms even on rich screens. */
    if (sh.scrim) {
        AnimateEntrance(sh.scrim, 0.0f, 0.0f, 1.0f, 0.0f, 0.16f, 0.0f);
    }
    /* Foreground containers animate pure GPU Transform (Translate2D) via cached pointers
     * (zero DOM tree walks) so compiled child text/SDF geometry stays coalesced. */
    if (screen == "title") {
        if (sh.anim_target_count >= 1 && sh.anim_targets[0]) {
            AnimateEntrance(sh.anim_targets[0], -22.0f, 0.0f, 1.0f, 1.0f, 0.20f, 0.0f);
        }
        if (sh.anim_target_count >= 2 && sh.anim_targets[1]) {
            AnimateEntrance(sh.anim_targets[1], 0.0f, 14.0f, 1.0f, 1.0f, 0.22f, 0.03f);
        }
    } else if (screen == "saves") {
        const float dir_x = is_back ? -14.0f : 14.0f;
        if (sh.anim_target_count >= 1 && sh.anim_targets[0]) {
            AnimateEntrance(sh.anim_targets[0], dir_x, 0.0f, 1.0f, 1.0f, 0.16f, 0.0f);
        }
    } else {
        const float dir_x = is_back ? -16.0f : 16.0f;
        if (sh.anim_target_count >= 1 && sh.anim_targets[0]) {
            AnimateEntrance(sh.anim_targets[0], dir_x, 0.0f, 1.0f, 1.0f, 0.17f, 0.0f);
        }
    }
}

void RmlRuntime::Impl::TriggerPaneEntrance(Rml::Element *pane, float dx_dp, float dy_dp)
{
    if (!pane) return;
    // Settings panes occupy the same rectangle. Replacing one translation on
    // the stack avoids advancing a separate animation on each hidden pane.
    auto *parent = pane->GetParentNode();
    if (parent && parent->IsClassSet("content-pane-stacked"))
        pane = parent;
    AnimateEntrance(pane, dx_dp, dy_dp, 1.0f, 1.0f, 0.13f, 0.0f);
}

void RmlRuntime::Impl::TriggerModalEntrance(Rml::ElementDocument *doc)
{
    if (!doc) return;
    for (const auto &kv : docs) {
        if (kv.second == doc) {
            auto sh_it = shell_slots.find(kv.first);
            if (sh_it != shell_slots.end() && sh_it->second.modal_box) {
                AnimateEntrance(sh_it->second.modal_box, 0.0f, 10.0f, 0.96f, 1.0f, 0.16f, 0.0f);
                return;
            }
            break;
        }
    }
    Rml::ElementList boxes;
    doc->GetElementsByClassName(boxes, "modal-box");
    for (Rml::Element *el : boxes) {
        AnimateEntrance(el, 0.0f, 10.0f, 0.96f, 1.0f, 0.16f, 0.0f);
    }
}

std::string RmlRuntime::Impl::ActivePromptStyleKey() const
{
    std::string style = ToLowerAscii(GetCvar("ui_prompt_style", "auto"));
    if (style == "auto" || style.empty()) {
        GamepadTelemetry t;
        if (host.get_gamepad_telemetry && host.get_gamepad_telemetry(t) &&
            t.connected && !t.prompt_family.empty()) {
            return ToLowerAscii(t.prompt_family);
        }
        if (using_gamepad) return "xbox";
        return "kbm";
    }
    return style;
}

void RmlRuntime::Impl::UpdatePromptGlyphs()
{
    std::string style = ToLowerAscii(GetCvar("ui_prompt_style", "auto"));
    if (style == "auto" || style.empty()) {
        if (using_gamepad) {
            GamepadTelemetry t;
            if (host.get_gamepad_telemetry && host.get_gamepad_telemetry(t) &&
                t.connected && !t.prompt_family.empty()) {
                style = ToLowerAscii(t.prompt_family);
            } else {
                style = "xbox";
            }
        } else {
            style = "kbm";
        }
    }
    if (style == "playstation") {
        SetBound(prompt_select, std::string("Cross"), "prompt_select");
        SetBound(prompt_back, std::string("Circle"), "prompt_back");
        SetBound(prompt_tabs, std::string("L1 / R1"), "prompt_tabs");
        SetBound(prompt_device, std::string("PlayStation"), "prompt_device");
    } else if (style == "nintendo") {
        SetBound(prompt_select, std::string("A"), "prompt_select");
        SetBound(prompt_back, std::string("B"), "prompt_back");
        SetBound(prompt_tabs, std::string("L / R"), "prompt_tabs");
        SetBound(prompt_device, std::string("Nintendo"), "prompt_device");
    } else if (style == "deck") {
        SetBound(prompt_select, std::string("A"), "prompt_select");
        SetBound(prompt_back, std::string("B"), "prompt_back");
        SetBound(prompt_tabs, std::string("L1 / R1"), "prompt_tabs");
        SetBound(prompt_device, std::string("Steam Deck"), "prompt_device");
    } else if (style == "xbox") {
        SetBound(prompt_select, std::string("A"), "prompt_select");
        SetBound(prompt_back, std::string("B"), "prompt_back");
        SetBound(prompt_tabs, std::string("LB / RB"), "prompt_tabs");
        SetBound(prompt_device, std::string("Xbox Gamepad"), "prompt_device");
    } else {
        SetBound(prompt_select, std::string("Enter"), "prompt_select");
        SetBound(prompt_back, std::string("Esc"), "prompt_back");
        SetBound(prompt_tabs, std::string("1-9"), "prompt_tabs");
        SetBound(prompt_device, std::string("Keyboard / Mouse"), "prompt_device");
    }
    UpdateShellPromptForScreen();
}

void RmlRuntime::Impl::UpdateShellPromptForScreen()
{
    const bool title_bd = (active_screen == "title" && in_game);
    const bool title_bd_idle = (active_screen == "title" && !in_game);
    const bool player_bd = (active_screen == "player" && cap_player_model_3d);
    const bool ingame_bd = (in_game && !title_bd && !player_bd);
    const bool tabs_vis = (active_screen == "settings");
    const bool con_vis = (active_screen == "title");

    std::string sel = "Select";
    std::string back = "Back";
    std::string right;

    if (active_screen == "settings") {
        sel = "Adjust";
        right = "Preset: " + preset_badge + "  |  " + status_notice;
    } else if (active_screen == "campaigns") {
        sel = "Start Map";
        right = (skill_count > 0) ? ("Skill: " + skill_label) : profile_title;
        if (cap_player_class_h2) right = "Class: " + player_h2_class_name + "  |  " + right;
    } else if (active_screen == "multiplayer") {
        sel = "Join / Host";
        right = "Profile: " + profile_key + "  |  " + status_notice;
    } else if (active_screen == "saves") {
        sel = cap_career ? (load_only ? "Load" : "Save") : "Load / Save / Delete";
        right = status_notice;
    } else if (active_screen == "demos") {
        sel = "Play Demo";
        right = demos_total_label + "  |  " + profile_title;
    } else if (active_screen == "mods") {
        sel = "Activate Mod";
        right = "Base: " + profile_key + "  |  Active: " + active_game_dir;
    } else if (active_screen == "player") {
        sel = "Change Option";
        right = "Player: " + player_name;
    } else if (cap_career) {
        back = quit_modal_open ? "Cancel" : (in_game && career_page == "main" ? "Resume" : "Back");
        right = "fnTech2";
    } else {
        back = "Back / Resume";
        right = "Input: " + prompt_device + "  |  Theme: " + theme_family_label;
    }

    is_player_3d_screen = player_bd;
    prompt_tabs_visible = tabs_vis;
    prompt_console_visible = con_vis;
    prompt_select_label = sel;
    prompt_back_label = back;
    prompt_right = right;

    auto it = shell_slots.find(active_screen);
    if (it == shell_slots.end()) return;
    ShellDomSlots &sh = it->second;
    bool changed = false;
    Rml::Element *scrim_target = sh.scrim ? sh.scrim : sh.backdrop;
    if (scrim_target && sh.title_backdrop != title_bd) {
        sh.title_backdrop = title_bd;
        scrim_target->SetClass("title-backdrop", title_bd);
        changed = true;
    }
    if (scrim_target && sh.title_backdrop_idle != title_bd_idle) {
        sh.title_backdrop_idle = title_bd_idle;
        scrim_target->SetClass("title-backdrop-idle", title_bd_idle);
        changed = true;
    }
    if (scrim_target && sh.player_backdrop != player_bd) {
        sh.player_backdrop = player_bd;
        scrim_target->SetClass("player-backdrop", player_bd);
        changed = true;
    }
    if (scrim_target && sh.in_game_backdrop != ingame_bd) {
        sh.in_game_backdrop = ingame_bd;
        scrim_target->SetClass("in-game-backdrop", ingame_bd);
        changed = true;
    }
    if (sh.tabs_item && sh.tabs_vis != tabs_vis) {
        sh.tabs_vis = tabs_vis;
        sh.tabs_item->SetClass("hidden", !tabs_vis);
        changed = true;
    }
    if (sh.con_item && sh.con_vis != con_vis) {
        sh.con_vis = con_vis;
        sh.con_item->SetClass("hidden", !con_vis);
        changed = true;
    }
    if (sh.sel_lbl && sh.cached_sel != sel) {
        sh.cached_sel = sel;
        sh.sel_lbl->SetText(sel);
        changed = true;
    }
    if (sh.back_lbl && sh.cached_back != back) {
        sh.cached_back = back;
        sh.back_lbl->SetText(back);
        changed = true;
    }
    if (sh.right_lbl && sh.cached_right != right) {
        sh.cached_right = right;
        sh.right_lbl->SetText(right);
        changed = true;
    }
    if (changed) dirty_layout = true;
}

void RmlRuntime::Impl::RefreshSkillLabels()
{
    const int sc = (ui_spec && ui_spec->skill_count >= 0) ? std::min(ui_spec->skill_count, FNTECH2_UI_MAX_SKILLS) : 4;
    SetBound(skill_count, sc, "skill_count");
    auto lbl = [&](int idx) -> std::string {
        const char *s = Com_GameUI_SkillLabel(ui_spec, player_h2_class_id, idx);
        return s ? std::string(s) : std::string();
    };
    SetBound(skill_label_0, lbl(0), "skill_label_0");
    SetBound(skill_label_1, lbl(1), "skill_label_1");
    SetBound(skill_label_2, lbl(2), "skill_label_2");
    SetBound(skill_label_3, lbl(3), "skill_label_3");
    if (sc > 0) {
        int clamped = std::clamp(skill_level, 0, sc - 1);
        SetBound(skill_level, clamped, "skill_level");
        SetBound(skill_label, lbl(clamped), "skill_label");
    } else {
        SetBound(skill_label, std::string("Standard"), "skill_label");
    }
}

void RmlRuntime::Impl::RefreshProfileCapabilitiesAndTheme()
{
    if (host.get_profile_key) SetBound(profile_key, host.get_profile_key(), "profile_key");
    if (host.get_profile_title) SetBound(profile_title, host.get_profile_title(), "profile_title");

    ui_spec = Com_GameUI_SpecByKey(profile_key.c_str());
    const fntech2_ui_caps_t caps = ui_spec ? ui_spec->caps : FNTECH2_UICAP_NONE;

    SetBound(cap_campaigns,        (caps & FNTECH2_UICAP_CAMPAIGNS) != 0ULL,        "cap_campaigns");
    SetBound(cap_career,           (caps & FNTECH2_UICAP_CAREER) != 0ULL,           "cap_career");
    SetBound(cap_skirmish_primary, (caps & FNTECH2_UICAP_SKIRMISH_PRIMARY) != 0ULL, "cap_skirmish_primary");
    SetBound(cap_multiplayer,      (caps & FNTECH2_UICAP_MULTIPLAYER) != 0ULL,      "cap_multiplayer");
    SetBound(cap_bots,             (caps & FNTECH2_UICAP_BOTS) != 0ULL,             "cap_bots");
    SetBound(cap_saves,            (caps & FNTECH2_UICAP_SAVES) != 0ULL,            "cap_saves");
    SetBound(cap_quicksave,        (caps & FNTECH2_UICAP_QUICKSAVE) != 0ULL,        "cap_quicksave");
    SetBound(cap_mods,             (caps & FNTECH2_UICAP_MODS) != 0ULL,             "cap_mods");
    SetBound(cap_demos,            (caps & FNTECH2_UICAP_DEMOS) != 0ULL,            "cap_demos");
    SetBound(cap_player_setup,     (caps & FNTECH2_UICAP_PLAYER_SETUP) != 0ULL,     "cap_player_setup");
    SetBound(cap_player_model_3d,  (caps & FNTECH2_UICAP_PLAYER_MODEL_3D) != 0ULL,  "cap_player_model_3d");
    SetBound(cap_player_colors_q1, (caps & FNTECH2_UICAP_PLAYER_COLORS_Q1) != 0ULL, "cap_player_colors_q1");
    SetBound(cap_player_class_h2,  (caps & FNTECH2_UICAP_PLAYER_CLASS_H2) != 0ULL,  "cap_player_class_h2");
    SetBound(cap_player_hand,      (caps & FNTECH2_UICAP_PLAYER_HAND) != 0ULL,      "cap_player_hand");
    SetBound(cap_player_railcolor, (caps & FNTECH2_UICAP_PLAYER_RAILCOLOR) != 0ULL, "cap_player_railcolor");
    SetBound(cap_online_services,  (caps & FNTECH2_UICAP_ONLINE_SERVICES) != 0ULL,  "cap_online_services");

    if (ui_spec) {
        SetBound(brand_subtitle, std::string(ui_spec->brand_subtitle ? ui_spec->brand_subtitle : "id Tech 2"), "brand_subtitle");
        SetBound(play_cta_label, std::string(ui_spec->play_cta_label ? ui_spec->play_cta_label : "Play"), "play_cta_label");
        std::string ctitle = ui_spec->campaigns_title ? ui_spec->campaigns_title : "Campaigns & Maps";
        SetBound(campaigns_title, ctitle, "campaigns_title");
        SetBound(campaigns_title_upper, ToUpperAscii(ctitle), "campaigns_title_upper");
        SetBound(mods_empty_hint, std::string(ui_spec->mods_empty_hint ? ui_spec->mods_empty_hint : ""), "mods_empty_hint");
        SetBound(demos_empty_hint, std::string(ui_spec->demos_empty_hint ? ui_spec->demos_empty_hint : ""), "demos_empty_hint");
        SetBound(gametype_count, std::max(1, ui_spec->gametype_count), "gametype_count");

        if (!defaults_seeded_for_profile) {
            defaults_seeded_for_profile = true;
            if (ui_spec->default_mp_map && ui_spec->default_mp_map[0]) {
                SetBound(host_map, std::string(ui_spec->default_mp_map), "host_map");
            }
            if (ui_spec->default_port > 0) {
                SetBound(direct_connect_addr, "127.0.0.1:" + std::to_string(ui_spec->default_port), "direct_connect_addr");
            }
        }
    }

    SetBound(mp_nav_label, std::string(cap_bots ? "Multiplayer & Bots" : "Multiplayer"), "mp_nav_label");
    SetBound(mp_screen_title, std::string(cap_bots ? "MULTIPLAYER & BOTS" : "MULTIPLAYER"), "mp_screen_title");
    SetBound(mp_host_tab_label, std::string(cap_bots ? "Create Server & Bots" : "Create Server"), "mp_host_tab_label");
    SetBound(mp_host_heading,
             std::string(cap_bots ? "Host Match with Zero-Authoring Recast/Detour Bots"
                                  : ("Host " + profile_title + " Match")),
             "mp_host_heading");
    SetBound(mp_host_subtitle,
             std::string(cap_bots ? "Configure match rules and runtime bot count/skill without console commands."
                                  : "Configure map, player slots, and match rules cleanly without console commands."),
             "mp_host_subtitle");

    const bool emblem_ok = (host.load_texture != nullptr);
    const int icon_mode = std::clamp(std::atoi(GetCvar("cl_gameIcon", "1").c_str()), 0, 2);
    SetBound(has_brand_emblem, emblem_ok, "has_brand_emblem");
    SetBound(emblem_src, emblem_ok ? ("emblem://profile/" + std::to_string(icon_mode)) : std::string(), "emblem_src");

    int lw = 0, lh = 0;
    const bool logo_ok = emblem_ok && host.get_game_logo_size && host.get_game_logo_size(lw, lh) && lw > 0 && lh > 0;
    SetBound(has_game_logo, logo_ok, "has_game_logo");
    SetBound(logo_src, logo_ok ? std::string("logo://profile") : std::string(), "logo_src");
    if (logo_ok) {
        const float s = std::min(356.0f / static_cast<float>(lw), 104.0f / static_cast<float>(lh));
        int dw = std::max(48, static_cast<int>(std::lround(static_cast<float>(lw) * s)));
        int dh = std::max(28, static_cast<int>(std::lround(static_cast<float>(lh) * s)));
        SetBound(logo_w_dp, std::to_string(dw) + "dp", "logo_w_dp");
        SetBound(logo_h_dp, std::to_string(dh) + "dp", "logo_h_dp");
    }

    RefreshSkillLabels();

    /* Theme synthesis + live reload on `ui_theme` change */
    std::string theme_cvar = GetCvar("ui_theme", "auto");
    std::string sig = profile_key + "|" + ToLowerAscii(theme_cvar);
    if (!theme_initialized || sig != applied_theme_sig) {
        applied_theme_sig = sig;
        active_theme = ResolveThemeTokens(profile_key, theme_cvar);
        SetBound(theme_family_label, active_theme.family_label, "theme_family_label");

        std::string override_rcss;
        if (host.load_vfs_file) {
            host.load_vfs_file("ui/theme_override.rcss", override_rcss);
        }
        std::string synthesized = SynthesizeThemeRcss(
            active_theme, override_rcss, host.load_texture != nullptr);
        if (file_iface) {
            file_iface->SetThemeRcss(std::move(synthesized));
        }

        if (theme_initialized) {
            Rml::Factory::ClearStyleSheetCache();
            Rml::Factory::ClearTemplateCache();
            DeferDocumentStyles(true);
            hud_pref_poll_frames = 16;
            if (con_osk) con_osk->ReloadTheme();
            dirty_layout = true;
        }
        theme_initialized = true;
    }
}

void RmlRuntime::Impl::DeferDocumentStyles(bool reload)
{
    // ActivateTheme recompiles every attached document synchronously, even
    // hidden ones. Keep the DOM and data bindings attached, but save the
    // rules until we know which page will actually be drawn this frame.
    auto defer = [&](Rml::ElementDocument *doc) {
        if (!doc) return;
        auto &pending = pending_styles[doc];
        pending.reload |= reload;
        if (!reload) {
            if (const auto *sheet = doc->GetStyleSheetContainer()) {
                pending.sheet = sheet->CombineStyleSheetContainer({});
                doc->SetStyleSheetContainer(nullptr);
            }
        }
    };
    for (auto &entry : docs) defer(entry.second);
    defer(hud_doc);
}

bool RmlRuntime::Impl::ApplyDocumentStyle(Rml::ElementDocument *doc)
{
    if (media_pending) {
        media_pending = false;
        DeferDocumentStyles(false);
        context->ActivateTheme("opaque-backing", opaque_backing);
        context->ActivateTheme("high-contrast", high_contrast);
        context->ActivateTheme("reduced-motion", reduced_motion);
        // Hidden documents still receive data updates. Restore their own
        // rules immediately so font and layout inheritance remain valid.
        // Precompile before attachment to defer recursive invalidation until
        // the page is shown or its idle turn arrives.
        for (auto &entry : pending_styles) {
            if (entry.first != doc && entry.second.sheet) {
                entry.second.sheet->UpdateCompiledStyleSheet(context);
                entry.first->SetStyleSheetContainer(std::move(entry.second.sheet));
            }
        }
    }

    auto it = pending_styles.find(doc);
    if (it == pending_styles.end()) return false;
    auto settings = docs.find("settings");
    if (settings != docs.end() && settings->second == doc) {
        ReleaseHiddenSettingRows();
        if (auto *backdrop = shell_slots.at("settings").backdrop)
            backdrop->SetClass("pending-layout", false);
    }
    if (it->second.reload) {
        ReloadDocumentTheme(doc);
    } else if (!it->second.sheet) {
        if (const auto *sheet = doc->GetStyleSheetContainer())
            it->second.sheet = sheet->CombineStyleSheetContainer({});
    }
    // Keep the last working rules if a mod document could not be reloaded.
    if (it->second.sheet && (!it->second.reload || !doc->GetStyleSheetContainer()))
        doc->SetStyleSheetContainer(std::move(it->second.sheet));
    pending_styles.erase(it);
    dirty_layout = true;
    return true;
}

void RmlRuntime::Impl::RefreshCoreState()
{
    RefreshProfileCapabilitiesAndTheme();

    if (host.get_renderer_name) {
        std::string rn = host.get_renderer_name();
        std::string lbl = (ToLowerAscii(rn) == "vulkan") ? "Vulkan" : "OpenGL";
        SetBound(renderer_label, lbl, "renderer_label");
    }
    if (host.get_version_string) SetBound(version_str, host.get_version_string(), "version_str");
    if (host.get_active_game_dir) SetBound(active_game_dir, host.get_active_game_dir(), "active_game_dir");
    if (host.get_base_game_dir) SetBound(base_game_dir, host.get_base_game_dir(), "base_game_dir");
    SetBound(is_mod_active, !active_game_dir.empty() && !base_game_dir.empty() && !EqualsIcase(active_game_dir, base_game_dir), "is_mod_active");

    char res_buf[64];
    std::snprintf(res_buf, sizeof(res_buf), "%dx%d", width, height);
    SetBound(resolution_label, std::string(res_buf), "resolution_label");

    if (skill_count > 0) {
        std::string sk_str = GetCvar("skill", "");
        if (!sk_str.empty()) {
            int sk = std::clamp(std::atoi(sk_str.c_str()), 0, skill_count - 1);
            if (sk != skill_level) {
                SetBound(skill_level, sk, "skill_level");
                RefreshSkillLabels();
            }
        }
    }

    bool ig = host.is_in_game ? host.is_in_game() : false;
    SetBound(in_game, ig, "in_game");
    if (ig) {
        std::string map_lbl = host.get_current_map_label ? host.get_current_map_label() : std::string();
        while (!map_lbl.empty() && (map_lbl.front() == ' ' || map_lbl.front() == '\t'))
            map_lbl.erase(map_lbl.begin());
        while (!map_lbl.empty() && (map_lbl.back() == ' ' || map_lbl.back() == '\t'))
            map_lbl.pop_back();
        if (map_lbl.size() > 34) {
            map_lbl.resize(31);
            map_lbl += "...";
        }
        std::string p_lbl = "PAUSED";
        if (!map_lbl.empty()) {
            p_lbl += "  \xC2\xB7  " + ToUpperAscii(map_lbl);
        } else {
            p_lbl += "  \xC2\xB7  IN SESSION";
        }
        const bool is_dm = (std::atoi(GetCvar("deathmatch", "0").c_str()) != 0);
        if (skill_count > 0 && !is_dm && !skill_label.empty()) {
            p_lbl += "  \xC2\xB7  " + ToUpperAscii(skill_label);
        }
        SetBound(pause_session_label, p_lbl, "pause_session_label");
        SetBound(hero_heading, std::string("Session Paused"), "hero_heading");
        SetBound(hero_subtitle, "Running " + profile_title + " on " + renderer_label + ". Press Resume or Esc to return immediately.", "hero_subtitle");
    } else {
        SetBound(pause_session_label, std::string("PAUSED  \xC2\xB7  IN SESSION"), "pause_session_label");
        SetBound(hero_heading, profile_title + " — Ready", "hero_heading");
        if (cap_skirmish_primary) {
            SetBound(hero_subtitle, brand_subtitle + "  —  Join a server, host a match, or choose an experience preset.", "hero_subtitle");
        } else if (!cap_multiplayer) {
            SetBound(hero_subtitle, brand_subtitle + "  —  Continue your campaign or choose an experience preset from Vanilla to Ultra.", "hero_subtitle");
        } else {
            SetBound(hero_subtitle, brand_subtitle + "  —  Select a campaign, multiplayer match, or experience preset from Vanilla to Ultra.", "hero_subtitle");
        }
    }

    /* Preset status */
    std::string pkey = GetCvar("ui_experience_preset", "balanced");
    experience_preset_t pid = Presets_FindByKey(pkey.c_str());
    if (pid == PRESET_INVALID) pid = PRESET_BALANCED;
    const preset_desc_t *pdesc = Presets_GetDesc(pid);
    presets_host_t ph = MakePresetsHost();
    bool custom = Presets_AnyRowModifiedWithHost(pid, &ph);
    SetBound(preset_key, std::string(pdesc->key), "preset_key");
    std::string badge = std::string(pdesc->label) + (custom ? " (Custom)" : "");
    SetBound(preset_badge, badge, "preset_badge");
    SyncActivePresetVisuals();

    /* Accessibility cvars + native RmlUi 6.3 @media (theme: ...) activation */
    const bool ob = std::atoi(GetCvar("ui_opaque_backing", "0").c_str()) != 0;
    const bool hc = std::atoi(GetCvar("ui_high_contrast", "0").c_str()) != 0;
    const bool rm = std::atoi(GetCvar("ui_reduced_motion", "0").c_str()) != 0;
    SetBound(opaque_backing, ob, "opaque_backing");
    SetBound(high_contrast, hc, "high_contrast");
    SetBound(reduced_motion, rm, "reduced_motion");
    // These notifications can be followed by more cvar writes or a page
    // switch. Keep the bound state current, then apply the final set once.
    media_pending = context && (context->IsThemeActive("opaque-backing") != ob ||
                                context->IsThemeActive("high-contrast") != hc ||
                                context->IsThemeActive("reduced-motion") != rm);

    int ts = std::atoi(GetCvar("ui_text_scale", "100").c_str());
    int ts_idx = 0;
    if (ts >= 200) ts_idx = 4;
    else if (ts >= 175) ts_idx = 3;
    else if (ts >= 150) ts_idx = 2;
    else if (ts >= 125) ts_idx = 1;
    SetBound(text_scale_idx, ts_idx, "text_scale_idx");

    /* HUD mode label */
    std::string hm = ToLowerAscii(GetCvar("ui_hud_mode", "classic"));
    std::string hlbl = "Classic";
    if (hm == "modern") hlbl = "Modern";
    else if (hm == "minimal") hlbl = "Minimal";
    else if (hm == "competitive") hlbl = "Competitive";
    SetBound(hud_mode_label, hlbl, "hud_mode_label");

    /* Display transaction status */
    SetBound(tx_dirty, tx.active && !tx.awaiting_confirm && tx.count > 0, "tx_dirty");
    SetBound(tx_awaiting_confirm, tx.awaiting_confirm, "tx_awaiting_confirm");
    if (tx.awaiting_confirm) {
        uint64_t now_ms = host.get_time_sec ? static_cast<uint64_t>(host.get_time_sec() * 1000.0) : 0ULL;
        int rem = static_cast<int>(SettingsTx_RemainingSeconds(&tx, now_ms));
        SetBound(tx_countdown, rem, "tx_countdown");
    }

    /* Optional rerelease online services status snapshot (q1re, q2re only; quiet when absent) */
    if (cap_online_services) {
        RefreshOnlineState(false);
    }

    UpdatePromptGlyphs();
}

Rml::ElementDocument *RmlRuntime::Impl::LoadOrGetDocument(const std::string &screen)
{
    auto it = docs.find(screen);
    if (it != docs.end()) return it->second;
    if (!context || fallback_screens.count(screen)) return nullptr;

    std::string path = "ui/" + screen + ".rml";
    if (cap_career && screen == "title")
        path = "ui/blendo.rml";
    Rml::ElementDocument *doc = context->LoadDocument(path);
    if (!doc) {
        fallback_screens.insert(screen);
        if (host.log) {
            std::string msg = "RmlUi: failed to load '" + path + "', falling back to classic UI for this screen.";
            host.log(1, msg.c_str());
        }
        return nullptr;
    }
    docs[screen] = doc;
    ShellDomSlots sh{};
    sh.backdrop = doc->GetElementById("shell-backdrop");
    // LoadDocument lays out the template before the prompts and generated
    // rows exist. Let Show (or Hide during prefetch) size the filled shell once.
    if (sh.backdrop) sh.backdrop->SetClass("pending-layout", false);
    sh.scrim = doc->GetElementById("shell-scrim");
    if (sh.scrim && cap_career && profile_key == "tfol")
        sh.scrim->SetClass("flights-scrim", true);
    sh.sel_lbl = VirtualListSlot::EnsureTextChild(doc->GetElementById("shell-p-sel"));
    sh.tabs_item = doc->GetElementById("shell-p-tabs");
    sh.back_lbl = VirtualListSlot::EnsureTextChild(doc->GetElementById("shell-p-back"));
    sh.con_item = doc->GetElementById("shell-p-con");
    sh.right_lbl = VirtualListSlot::EnsureTextChild(doc->GetElementById("shell-p-right"));
    if (sh.sel_lbl) sh.cached_sel = "Select";
    if (sh.back_lbl) sh.cached_back = "Back";

    /* Cache per-screen entrance/modal/search/preview DOM targets ONCE at document load */
    if (screen == "title") {
        if (cap_career) {
            // Keep a text action whenever an installed bitmap is absent or
            // undecodable. Image layout alone cannot detect a missing texture.
            Rml::ElementList images;
            doc->GetElementsByClassName(images, "career-art");
            for (auto *img : images) {
                Rml::Vector2f size{};
                float ratio = 0.0f;
                if (img->GetIntrinsicDimensions(size, ratio) && size.x > 0 && size.y > 0)
                    img->GetParentNode()->SetClass("with-art", true);
                else
                    img->SetClass("hidden", true);
            }
        }
        Rml::ElementList rails, plinths;
        doc->GetElementsByClassName(rails, "title-rail");
        doc->GetElementsByClassName(plinths, "title-plinth");
        if (!rails.empty()) sh.anim_targets[sh.anim_target_count++] = rails[0];
        if (!plinths.empty()) sh.anim_targets[sh.anim_target_count++] = plinths[0];
        sh.title_cta_resume = doc->GetElementById("title-cta-resume");
        sh.title_cta_play = doc->GetElementById("title-cta-play");
    } else if (screen == "saves") {
        Rml::ElementList headers;
        doc->GetElementsByClassName(headers, "header");
        if (!headers.empty()) sh.anim_targets[sh.anim_target_count++] = headers[0];
    } else {
        Rml::ElementList shells;
        doc->GetElementsByClassName(shells, "shell");
        if (!shells.empty()) sh.anim_targets[sh.anim_target_count++] = shells[0];
    }
    {
        Rml::ElementList boxes;
        doc->GetElementsByClassName(boxes, "modal-box");
        if (!boxes.empty()) sh.modal_box = boxes[0];
    }
    if (screen == "settings") {
        sh.search_input = doc->GetElementById("settings-search-input");
    } else if (screen == "campaigns") {
        sh.search_input = doc->GetElementById("maps-search-input");
    } else if (screen == "multiplayer") {
        sh.search_input = doc->GetElementById("servers-search-input");
        sh.mp_panes[0] = doc->GetElementById("mp-pane-0");
        sh.mp_panes[1] = doc->GetElementById("mp-pane-1");
        sh.mp_panes[2] = doc->GetElementById("mp-pane-2");
        sh.mp_panes[3] = doc->GetElementById("mp-pane-3");
    } else if (screen == "demos") {
        sh.search_input = doc->GetElementById("demos-search-input");
    } else if (screen == "player") {
        sh.preview_viewport = doc->GetElementById("preview-viewport");
    }

    shell_slots[screen] = std::move(sh);
    InitDocumentSlots(screen, doc);
    return doc;
}

bool RmlRuntime::Impl::SwitchScreen(const std::string &screen, bool push_history)
{
    double t0 = host.get_time_sec ? host.get_time_sec() : 0.0;
    Rml::ElementDocument *doc = LoadOrGetDocument(screen);
    if (!doc) return false;

    const bool was_open = menu_open;
    const std::string prev_screen = active_screen;
    if (!active_screen.empty() && active_screen != screen) {
        auto prev_it = docs.find(active_screen);
        if (prev_it != docs.end() && prev_it->second) {
            if (active_screen == "settings" && (media_pending || pending_styles.count(prev_it->second))) {
                // Hide updates layout synchronously. Skip sizing controls
                // that are about to be restyled off screen. Always queue
                // restoration, even if RefreshScreenData cancels the change.
                pending_styles.try_emplace(prev_it->second);
                ReleaseHiddenSettingRows();
                if (auto *backdrop = shell_slots.at(active_screen).backdrop)
                    backdrop->SetClass("pending-layout", true);
            }
            prev_it->second->Hide();
        }
        if (push_history) screen_stack.push_back(active_screen);
    }

    active_screen = screen;
    menu_open = true;
    career_focus_pending = cap_career && screen == "title";
    RefreshScreenData(screen);
    ApplyDocumentStyle(doc);
    if (sys_iface) sys_iface->SyncClockToHost();
    doc->Show();
    if (!was_open || prev_screen != screen) {
        const bool is_back = (!push_history && !prev_screen.empty() && prev_screen != screen);
        TriggerScreenEntrance(doc, screen, is_back);
        if (screen == "title" && !cap_career) {
            auto sh_it = shell_slots.find("title");
            if (sh_it != shell_slots.end()) {
                Rml::Element *cta = in_game ? sh_it->second.title_cta_resume : sh_it->second.title_cta_play;
                if (cta) cta->Focus();
            }
        }
        if (ui_spec && !was_open) {
            PlayMenuSound(ui_spec->menu_sound_open);
        } else if (ui_spec && push_history) {
            PlayMenuSound(ui_spec->menu_sound_select);
        }
    }
    dirty_layout = true;
    last_activity_sec = host.get_time_sec ? host.get_time_sec() : 0.0;
    double t1 = last_activity_sec;
    stats.last_page_open_ms = (t1 - t0) * 1000.0;
    return true;
}

void RmlRuntime::Impl::RegisterDataModel()
{
    Rml::DataModelConstructor ctor = context->CreateDataModel("ui");
    if (!ctor) return;

    if (auto sh = ctor.RegisterStruct<SettingRowView>()) {
        sh.RegisterMember("key", &SettingRowView::key);
        sh.RegisterMember("label", &SettingRowView::label);
        sh.RegisterMember("desc", &SettingRowView::desc);
        sh.RegisterMember("value_label", &SettingRowView::value_label);
        sh.RegisterMember("enabled", &SettingRowView::enabled);
        sh.RegisterMember("modified", &SettingRowView::modified);
    }
    ctor.RegisterArray<std::vector<SettingRowView>>();

    if (auto mh = ctor.RegisterStruct<MapItem>()) {
        mh.RegisterMember("title", &MapItem::title);
        mh.RegisterMember("bsp", &MapItem::bsp);
        mh.RegisterMember("types", &MapItem::types);
        mh.RegisterMember("levelshot", &MapItem::levelshot);
    }
    ctor.RegisterArray<std::vector<MapItem>>();

    if (auto svh = ctor.RegisterStruct<ServerItem>()) {
        svh.RegisterMember("name", &ServerItem::name);
        svh.RegisterMember("map", &ServerItem::map);
        svh.RegisterMember("players", &ServerItem::players);
        svh.RegisterMember("address", &ServerItem::address);
        svh.RegisterMember("ping", &ServerItem::ping);
    }
    ctor.RegisterArray<std::vector<ServerItem>>();

    if (auto sah = ctor.RegisterStruct<SaveItem>()) {
        sah.RegisterMember("slot", &SaveItem::slot);
        sah.RegisterMember("label", &SaveItem::label);
        sah.RegisterMember("comment", &SaveItem::comment);
        sah.RegisterMember("occupied", &SaveItem::occupied);
        sah.RegisterMember("writable", &SaveItem::writable);
        sah.RegisterMember("deletable", &SaveItem::deletable);
    }
    ctor.RegisterArray<std::vector<SaveItem>>();

    if (auto dh = ctor.RegisterStruct<DemoItem>()) {
        dh.RegisterMember("name", &DemoItem::name);
        dh.RegisterMember("ext", &DemoItem::ext);
    }
    ctor.RegisterArray<std::vector<DemoItem>>();

    if (auto mdh = ctor.RegisterStruct<ModItem>()) {
        mdh.RegisterMember("title", &ModItem::title);
        mdh.RegisterMember("dir", &ModItem::dir);
    }
    ctor.RegisterArray<std::vector<ModItem>>();

    if (auto sth = ctor.RegisterStruct<StorageRowView>()) {
        sth.RegisterMember("folder_index", &StorageRowView::folder_index);
        sth.RegisterMember("label", &StorageRowView::label);
        sth.RegisterMember("path", &StorageRowView::path);
        sth.RegisterMember("size_label", &StorageRowView::size_label);
    }
    ctor.RegisterArray<std::vector<StorageRowView>>();

    ctor.Bind("profile_key", &profile_key);
    ctor.Bind("profile_title", &profile_title);
    ctor.Bind("brand_subtitle", &brand_subtitle);
    ctor.Bind("theme_family_label", &theme_family_label);
    ctor.Bind("has_brand_emblem", &has_brand_emblem);
    ctor.Bind("emblem_src", &emblem_src);
    ctor.Bind("has_game_logo", &has_game_logo);
    ctor.Bind("logo_src", &logo_src);
    ctor.Bind("logo_w_dp", &logo_w_dp);
    ctor.Bind("logo_h_dp", &logo_h_dp);
    ctor.Bind("renderer_label", &renderer_label);
    ctor.Bind("version_str", &version_str);
    ctor.Bind("resolution_label", &resolution_label);
    ctor.Bind("active_game_dir", &active_game_dir);
    ctor.Bind("base_game_dir", &base_game_dir);
    ctor.Bind("is_mod_active", &is_mod_active);
    ctor.Bind("preset_key", &preset_key);
    ctor.Bind("preset_badge", &preset_badge);
    ctor.Bind("hud_mode_label", &hud_mode_label);
    ctor.Bind("hero_heading", &hero_heading);
    ctor.Bind("hero_subtitle", &hero_subtitle);
    ctor.Bind("status_notice", &status_notice);
    ctor.Bind("play_cta_label", &play_cta_label);
    ctor.Bind("campaigns_title", &campaigns_title);
    ctor.Bind("campaigns_title_upper", &campaigns_title_upper);
    ctor.Bind("mods_empty_hint", &mods_empty_hint);
    ctor.Bind("demos_empty_hint", &demos_empty_hint);
    ctor.Bind("mp_nav_label", &mp_nav_label);
    ctor.Bind("mp_screen_title", &mp_screen_title);
    ctor.Bind("mp_host_tab_label", &mp_host_tab_label);
    ctor.Bind("mp_host_heading", &mp_host_heading);
    ctor.Bind("mp_host_subtitle", &mp_host_subtitle);
    ctor.Bind("pause_session_label", &pause_session_label);
    ctor.Bind("in_game", &in_game);
    ctor.Bind("quit_modal_open", &quit_modal_open);

    ctor.Bind("cap_campaigns", &cap_campaigns);
    ctor.Bind("cap_career", &cap_career);
    ctor.Bind("career_page", &career_page);
    ctor.Bind("career_choice", &career_choice);
    ctor.Bind("career_icon", &career_icon);
    ctor.Bind("career_effects", &career_effects);
    ctor.Bind("career_music", &career_music);
    ctor.Bind("career_sensitivity", &career_sensitivity);
    ctor.Bind("career_sensitivity_bar", &career_sensitivity_bar);
    ctor.Bind("career_invert", &career_invert);
    ctor.Bind("career_gamepad", &career_gamepad);
    ctor.Bind("load_only", &load_only);
    ctor.Bind("cap_skirmish_primary", &cap_skirmish_primary);
    ctor.Bind("cap_multiplayer", &cap_multiplayer);
    ctor.Bind("cap_bots", &cap_bots);
    ctor.Bind("cap_saves", &cap_saves);
    ctor.Bind("cap_quicksave", &cap_quicksave);
    ctor.Bind("cap_mods", &cap_mods);
    ctor.Bind("cap_demos", &cap_demos);
    ctor.Bind("cap_player_setup", &cap_player_setup);
    ctor.Bind("cap_player_model_3d", &cap_player_model_3d);
    ctor.Bind("cap_player_colors_q1", &cap_player_colors_q1);
    ctor.Bind("cap_player_class_h2", &cap_player_class_h2);
    ctor.Bind("cap_player_hand", &cap_player_hand);
    ctor.Bind("cap_player_railcolor", &cap_player_railcolor);
    ctor.Bind("cap_online_services", &cap_online_services);
    ctor.Bind("is_player_3d_screen", &is_player_3d_screen);

    ctor.Bind("opaque_backing", &opaque_backing);
    ctor.Bind("high_contrast", &high_contrast);
    ctor.Bind("reduced_motion", &reduced_motion);
    ctor.Bind("text_scale_idx", &text_scale_idx);

    ctor.Bind("prompt_select", &prompt_select);
    ctor.Bind("prompt_back", &prompt_back);
    ctor.Bind("prompt_tabs", &prompt_tabs);
    ctor.Bind("prompt_device", &prompt_device);
    ctor.Bind("prompt_select_label", &prompt_select_label);
    ctor.Bind("prompt_back_label", &prompt_back_label);
    ctor.Bind("prompt_tabs_visible", &prompt_tabs_visible);
    ctor.Bind("prompt_console_visible", &prompt_console_visible);
    ctor.Bind("prompt_right", &prompt_right);

    ctor.Bind("settings_tab", &settings_tab);
    ctor.Bind("settings_filter", &settings_filter);
    ctor.Bind("settings_has_paging", &settings_has_paging);
    ctor.Bind("settings_window_label", &settings_window_label);
    ctor.Bind("visible_settings", &visible_settings);
    ctor.Bind("subcat_1", &tab_subcats[1]);
    ctor.Bind("subcat_2", &tab_subcats[2]);
    ctor.Bind("subcat_3", &tab_subcats[3]);
    ctor.Bind("subcat_4", &tab_subcats[4]);
    ctor.Bind("subcat_5", &tab_subcats[5]);
    ctor.Bind("gp_tester_open", &gp_tester_open);
    ctor.Bind("keybind_cat", &keybind_cat);
    ctor.Bind("bind_capture_active", &bind_capture_active);
    ctor.Bind("bind_capture_label", &bind_capture_label);
    ctor.Bind("now_playing_label", &now_playing_label);
    ctor.Bind("now_playing_paused", &now_playing_paused);
    ctor.Bind("gp_status_title", &gp_status_title);
    ctor.Bind("gp_status_meta", &gp_status_meta);
    ctor.Bind("gp_battery_pill", &gp_battery_pill);
    ctor.Bind("gp_low_battery", &gp_low_battery);
    ctor.Bind("gp_sticks_label", &gp_sticks_label);
    ctor.Bind("gp_gyro_label", &gp_gyro_label);
    ctor.Bind("gp_cal_label", &gp_cal_label);
    ctor.Bind("gp_rumble_label", &gp_rumble_label);
    ctor.Bind("gp_dz_l_pct", &gp_dz_l_pct);
    ctor.Bind("gp_dz_r_pct", &gp_dz_r_pct);
    ctor.Bind("gp_out_off", &gp_out_off);
    ctor.Bind("gp_out_sz", &gp_out_sz);
    ctor.Bind("gp_dz_l_off", &gp_dz_l_off);
    ctor.Bind("gp_dz_l_sz", &gp_dz_l_sz);
    ctor.Bind("gp_dz_r_off", &gp_dz_r_off);
    ctor.Bind("gp_dz_r_sz", &gp_dz_r_sz);
    ctor.Bind("gp_dot_lx", &gp_dot_lx);
    ctor.Bind("gp_dot_ly", &gp_dot_ly);
    ctor.Bind("gp_dot_rx", &gp_dot_rx);
    ctor.Bind("gp_dot_ry", &gp_dot_ry);
    ctor.Bind("gp_l_coord", &gp_l_coord);
    ctor.Bind("gp_r_coord", &gp_r_coord);
    ctor.Bind("gp_lt_pct", &gp_lt_pct);
    ctor.Bind("gp_rt_pct", &gp_rt_pct);
    ctor.Bind("gp_lt_width", &gp_lt_width);
    ctor.Bind("gp_rt_width", &gp_rt_width);
    ctor.Bind("gp_buttons_mask", &gp_buttons_mask);
    for (int i = 0; i < 16; i++) {
        char bname[16];
        std::snprintf(bname, sizeof(bname), "gp_btn_%d", i);
        ctor.Bind(bname, &gp_btn[i]);
    }
    ctor.Bind("gp_lbl_south", &gp_lbl_south);
    ctor.Bind("gp_lbl_east", &gp_lbl_east);
    ctor.Bind("gp_lbl_west", &gp_lbl_west);
    ctor.Bind("gp_lbl_north", &gp_lbl_north);
    ctor.Bind("gp_lbl_lb", &gp_lbl_lb);
    ctor.Bind("gp_lbl_rb", &gp_lbl_rb);
    ctor.Bind("gp_lbl_lt", &gp_lbl_lt);
    ctor.Bind("gp_lbl_rt", &gp_lbl_rt);
    ctor.Bind("gp_lbl_back", &gp_lbl_back);
    ctor.Bind("gp_lbl_start", &gp_lbl_start);
    for (int i = 0; i < 16; i++) {
        char var_name[16];
        std::snprintf(var_name, sizeof(var_name), "gp_gt_%d", i);
        ctor.Bind(var_name, &gp_gt[i]);
    }
    ctor.Bind("storage_mode_label", &storage_mode_label);
    ctor.Bind("storage_cache_summary", &storage_cache_summary);
    ctor.Bind("storage_rows", &storage_rows);
    ctor.Bind("tx_dirty", &tx_dirty);
    ctor.Bind("tx_awaiting_confirm", &tx_awaiting_confirm);
    ctor.Bind("tx_countdown", &tx_countdown);

    ctor.Bind("skill_count", &skill_count);
    ctor.Bind("skill_label_0", &skill_label_0);
    ctor.Bind("skill_label_1", &skill_label_1);
    ctor.Bind("skill_label_2", &skill_label_2);
    ctor.Bind("skill_label_3", &skill_label_3);
    ctor.Bind("skill_level", &skill_level);
    ctor.Bind("skill_label", &skill_label);
    ctor.Bind("maps_filter", &maps_filter);
    ctor.Bind("maps_mode_filter", &maps_mode_filter);
    ctor.Bind("vis_maps", &vis_maps);
    ctor.Bind("maps_total_label", &maps_total_label);
    ctor.Bind("maps_window_label", &maps_window_label);
    ctor.Bind("maps_visible_count", &maps_visible_count);
    ctor.Bind("selected_map_bsp", &selected_map_bsp);
    ctor.Bind("selected_map_title", &selected_map_title);
    ctor.Bind("selected_map_types", &selected_map_types);
    ctor.Bind("selected_map_levelshot", &selected_map_levelshot);
    ctor.Bind("selected_map_has_levelshot", &selected_map_has_levelshot);
    ctor.Bind("episodes_count", &episodes_count);

    ctor.Bind("mp_tab", &mp_tab);
    ctor.Bind("gametype_count", &gametype_count);
    ctor.Bind("servers_filter", &servers_filter);
    ctor.Bind("srv_non_empty", &srv_non_empty);
    ctor.Bind("srv_not_full", &srv_not_full);
    ctor.Bind("srv_no_password", &srv_no_password);
    ctor.Bind("srv_low_ping", &srv_low_ping);
    ctor.Bind("srv_compat_only", &srv_compat_only);
    ctor.Bind("selected_server_addr", &selected_server_addr);
    ctor.Bind("selected_server_title", &selected_server_title);
    ctor.Bind("selected_server_meta", &selected_server_meta);
    ctor.Bind("selected_server_roster", &selected_server_roster);
    ctor.Bind("selected_server_rules", &selected_server_rules);
    ctor.Bind("selected_server_valid", &selected_server_valid);
    ctor.Bind("selected_server_full", &selected_server_full);
    ctor.Bind("direct_connect_addr", &direct_connect_addr);
    ctor.Bind("vis_servers", &vis_servers);
    ctor.Bind("servers_total_label", &servers_total_label);
    ctor.Bind("servers_window_label", &servers_window_label);
    ctor.Bind("host_map", &host_map);
    ctor.Bind("host_map_title", &host_map_title);
    ctor.Bind("host_map_types", &host_map_types);
    ctor.Bind("host_map_levelshot", &host_map_levelshot);
    ctor.Bind("host_map_has_levelshot", &host_map_has_levelshot);
    ctor.Bind("host_hostname", &host_hostname);
    ctor.Bind("host_rules_label", &host_rules_label);
    ctor.Bind("host_maxclients", &host_maxclients);
    ctor.Bind("host_fraglimit_label", &host_fraglimit_label);
    ctor.Bind("host_timelimit_label", &host_timelimit_label);
    ctor.Bind("host_dmflags", &host_dmflags);
    ctor.Bind("dmf_falling", &dmf_falling);
    ctor.Bind("dmf_weapstay", &dmf_weapstay);
    ctor.Bind("dmf_instant", &dmf_instant);
    ctor.Bind("dmf_powerups", &dmf_powerups);
    ctor.Bind("dmf_health", &dmf_health);
    ctor.Bind("dmf_armor", &dmf_armor);
    ctor.Bind("dmf_farthest", &dmf_farthest);
    ctor.Bind("dmf_samemap", &dmf_samemap);
    ctor.Bind("dmf_forcerespawn", &dmf_forcerespawn);
    ctor.Bind("dmf_infammo", &dmf_infammo);
    ctor.Bind("dmf_fixedfov", &dmf_fixedfov);
    ctor.Bind("dmf_quaddrop", &dmf_quaddrop);
    ctor.Bind("host_bots", &host_bots);
    ctor.Bind("host_bot_skill", &host_bot_skill);
    ctor.Bind("host_bot_skill_label", &host_bot_skill_label);
    ctor.Bind("host_bot_autofill_label", &host_bot_autofill_label);
    ctor.Bind("host_comp_ruleset_label", &host_comp_ruleset_label);
    ctor.Bind("host_antilag_label", &host_antilag_label);
    ctor.Bind("host_lobby_access", &host_lobby_access);
    ctor.Bind("host_lobby_access_label", &host_lobby_access_label);
    ctor.Bind("host_lobby_crossplay", &host_lobby_crossplay);
    ctor.Bind("host_lobby_crossplay_label", &host_lobby_crossplay_label);
    ctor.Bind("online_any_loaded", &online_any_loaded);
    ctor.Bind("online_platform_loaded", &online_platform_loaded);
    ctor.Bind("online_platform_logged_on", &online_platform_logged_on);
    ctor.Bind("online_service_loaded", &online_service_loaded);
    ctor.Bind("online_signed_in", &online_signed_in);
    ctor.Bind("online_in_lobby", &online_in_lobby);
    ctor.Bind("online_is_host", &online_is_host);
    ctor.Bind("online_can_signin", &online_can_signin);
    ctor.Bind("online_can_search_lobbies", &online_can_search_lobbies);
    ctor.Bind("online_can_host_lobby", &online_can_host_lobby);
    ctor.Bind("online_has_chat", &online_has_chat);
    ctor.Bind("online_has_voice", &online_has_voice);
    ctor.Bind("online_voice_tx", &online_voice_tx);
    ctor.Bind("online_has_friends", &online_has_friends);
    ctor.Bind("online_has_overlay", &online_has_overlay);
    ctor.Bind("online_has_addons", &online_has_addons);
    ctor.Bind("online_platform_label", &online_platform_label);
    ctor.Bind("online_session_label", &online_session_label);
    ctor.Bind("online_title_badge", &online_title_badge);
    ctor.Bind("online_room_code", &online_room_code);
    ctor.Bind("online_active_lobby_title", &online_active_lobby_title);
    ctor.Bind("online_active_lobby_meta", &online_active_lobby_meta);
    ctor.Bind("online_voice_label", &online_voice_label);
    ctor.Bind("online_join_code_input", &online_join_code_input);
    ctor.Bind("online_chat_input", &online_chat_input);
    ctor.Bind("online_filter_crossplay", &online_filter_crossplay);
    ctor.Bind("online_filter_not_full", &online_filter_not_full);
    ctor.Bind("online_lobbies_count", &online_lobbies_count);
    ctor.Bind("online_members_count", &online_members_count);
    ctor.Bind("online_friends_count", &online_friends_count);
    ctor.Bind("online_addons_count", &online_addons_count);
    ctor.Bind("mods_tab", &mods_tab);
    ctor.Bind("fav_new_addr", &fav_new_addr);
    ctor.Bind("favs_count", &favs_count);

    ctor.Bind("vis_saves", &vis_saves);
    ctor.Bind("save_modal_open", &save_modal_open);
    ctor.Bind("save_modal_title", &save_modal_title);
    ctor.Bind("save_modal_body", &save_modal_body);
    ctor.Bind("save_modal_confirm_label", &save_modal_confirm_label);

    ctor.Bind("demos_filter", &demos_filter);
    ctor.Bind("vis_demos", &vis_demos);
    ctor.Bind("demos_total_label", &demos_total_label);
    ctor.Bind("demos_window_label", &demos_window_label);
    ctor.Bind("demos_visible_count", &demos_visible_count);
    ctor.Bind("demo_recording", &demo_recording);
    ctor.Bind("demo_playing", &demo_playing);
    ctor.Bind("demo_paused", &demo_paused);
    ctor.Bind("demo_record_name", &demo_record_name);

    ctor.Bind("vis_mods", &vis_mods);
    ctor.Bind("mods_visible_count", &mods_visible_count);

    ctor.Bind("player_name", &player_name);
    ctor.Bind("player_model", &player_model);
    ctor.Bind("player_skin", &player_skin);
    ctor.Bind("player_gender", &player_gender);
    ctor.Bind("player_vwep_label", &player_vwep_label);
    ctor.Bind("player_hand_label", &player_hand_label);
    ctor.Bind("player_rail_color", &player_rail_color);
    ctor.Bind("player_rail_spiral_color", &player_rail_spiral_color);
    ctor.Bind("player_q1_shirt_label", &player_q1_shirt_label);
    ctor.Bind("player_q1_pants_label", &player_q1_pants_label);
    ctor.Bind("player_q1_shirt_hex", &player_q1_shirt_hex);
    ctor.Bind("player_q1_pants_hex", &player_q1_pants_hex);
    ctor.Bind("player_h2_class_id", &player_h2_class_id);
    ctor.Bind("player_h2_class_name", &player_h2_class_name);
    ctor.Bind("player_h2_portrait_src", &player_h2_portrait_src);
    ctor.Bind("player_h2_has_portrait", &player_h2_has_portrait);

    ctor.Bind("hud_slot_count", &hud_slot_count);
    for (int i = 0; i < FNTECH2_UI_MAX_HUD_SLOTS; ++i) {
        char lname[24], vname[24];
        std::snprintf(lname, sizeof(lname), "hud_slot_lbl_%d", i);
        std::snprintf(vname, sizeof(vname), "hud_slot_val_%d", i);
        ctor.Bind(lname, &hud_slot_lbl[i]);
        ctor.Bind(vname, &hud_slot_val[i]);
    }
    ctor.Bind("hud_fps_label", &hud_fps_label);
    ctor.Bind("hud_ping_label", &hud_ping_label);
    ctor.Bind("hud_speed_label", &hud_speed_label);
    ctor.Bind("hud_clock_label", &hud_clock_label);
    ctor.Bind("hud_map_label", &hud_map_label);
    ctor.Bind("hud_now_playing", &hud_now_playing);
    ctor.Bind("hud_subtitle_line", &hud_subtitle_line);
    ctor.Bind("hud_subtitle_line_1", &hud_subtitle_line_1);
    ctor.Bind("hud_subtitle_line_2", &hud_subtitle_line_2);
    ctor.Bind("hud_subtitle_line_3", &hud_subtitle_line_3);

    /* Visual HUD Designer data bindings */
    ctor.Bind("he_sel_name", &he_sel_name);
    ctor.Bind("he_sel_desc", &he_sel_desc);
    ctor.Bind("he_sel_zone", &he_sel_zone);
    ctor.Bind("he_sel_vis", &he_sel_vis);
    ctor.Bind("he_sel_scale", &he_sel_scale);
    ctor.Bind("he_hud_mode_lbl", &he_hud_mode_lbl);
    ctor.Bind("he_hud_font_lbl", &he_hud_font_lbl);
    ctor.Bind("he_hud_bg_lbl", &he_hud_bg_lbl);
    ctor.Bind("he_hud_accent_lbl", &he_hud_accent_lbl);
    ctor.Bind("he_hud_bars_lbl", &he_hud_bars_lbl);
    ctor.Bind("he_hud_scale_lbl", &he_hud_scale_lbl);
    ctor.Bind("he_hud_safe_lbl", &he_hud_safe_lbl);
    ctor.Bind("he_hud_alpha_lbl", &he_hud_alpha_lbl);
    ctor.Bind("he_wbar_lbl", &he_wbar_lbl);
    ctor.Bind("he_chat_mode_lbl", &he_chat_mode_lbl);
    ctor.Bind("he_chat_lines_lbl", &he_chat_lines_lbl);
    ctor.Bind("he_chat_width_lbl", &he_chat_width_lbl);
    ctor.Bind("he_chat_ts_lbl", &he_chat_ts_lbl);
    ctor.Bind("he_chat_notify_lbl", &he_chat_notify_lbl);
    ctor.Bind("he_map_lbl", &he_map_lbl);
    ctor.Bind("he_grid_lbl", &he_grid_lbl);
    ctor.Bind("he_status_lbl", &he_status_lbl);

    ctor.BindEventCallback("he_select_widget", [this](Rml::DataModelHandle, Rml::Event &ev, const Rml::VariantList &args) {
        ev.StopPropagation();
        if (args.empty()) return;
        HudWidgetId wid = HudWidgetId::Vitals;
        if (ParseHudWidgetId(args[0].Get<Rml::String>(), wid)) {
            HudEditorSelectWidget(wid);
        }
    });
    ctor.BindEventCallback("he_snap_zone", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        HudZone z = HudZone::BottomLeft;
        if (ParseHudZone(args[0].Get<Rml::String>(), z)) {
            HudEditorMoveSelectedToZone(z);
        }
    });
    ctor.BindEventCallback("he_toggle_vis", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &) {
        HudEditorToggleSelectedVis();
    });
    ctor.BindEventCallback("he_step_scale", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        HudEditorStepSelectedScale(args.empty() ? 1 : args[0].Get<int>());
    });
    ctor.BindEventCallback("he_apply_preset", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (!args.empty()) HudEditorApplyPreset(args[0].Get<Rml::String>());
    });
    ctor.BindEventCallback("he_set_scenario", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        int sc = args.empty() ? 0 : std::clamp(args[0].Get<int>(), 0, 3);
        hud_editor.preview_scenario = sc;
        if (ui_spec) PlayMenuSound(ui_spec->menu_sound_move);
        SyncHudEditorView();
    });
    ctor.BindEventCallback("he_toggle_grid", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &) {
        hud_editor.show_grid = !hud_editor.show_grid;
        hud_editor.show_safe_frame = hud_editor.show_grid;
        if (ui_spec) PlayMenuSound(ui_spec->menu_sound_move);
        SyncHudEditorView();
    });
    ctor.BindEventCallback("he_step_global", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        std::string prop = args[0].Get<Rml::String>();
        int dir = (args.size() >= 2) ? args[1].Get<int>() : 1;
        HudEditorStepGlobal(prop, dir);
    });
    ctor.BindEventCallback("he_save_close", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &) {
        // Changes are already live. Re-serializing here would overwrite a reverted layout.
        HandleAction("back");
    });
    ctor.BindEventCallback("he_revert", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &) {
        HudEditorRevertDraft();
    });
    ctor.BindEventCallback("he_reset_all", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &) {
        HudEditorResetAll();
    });

    ctor.BindEventCallback("action", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (!args.empty()) HandleAction(args[0].Get<Rml::String>());
    });
    ctor.BindEventCallback("open_screen", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        const auto screen = args[0].Get<Rml::String>();
        if (screen == "settings" && args.size() > 1) {
            settings_tab = std::clamp(args[1].Get<int>(), 0, static_cast<int>(kSettingsTotalTabs) - 1);
            SetBound(settings_filter, std::string(), "settings_filter");
        }
        SwitchScreen(screen, true);
    });
    ctor.BindEventCallback("apply_preset", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (!args.empty()) ApplyPreset(args[0].Get<Rml::String>());
    });
    ctor.BindEventCallback("step_preset", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        int dir = args.empty() ? 1 : args[0].Get<int>();
        experience_preset_t pid = Presets_FindByKey(preset_key.c_str());
        int idx = (pid >= 0 && pid < PRESET_COUNT) ? static_cast<int>(pid) : static_cast<int>(PRESET_BALANCED);
        idx = (idx + dir + PRESET_COUNT) % PRESET_COUNT;
        const preset_desc_t *desc = Presets_GetDesc(static_cast<experience_preset_t>(idx));
        if (desc && desc->key) ApplyPreset(desc->key);
    });
    ctor.BindEventCallback("set_settings_tab", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (!args.empty()) {
            int next_tab = std::clamp(args[0].Get<int>(), 0, static_cast<int>(kSettingsTotalTabs) - 1);
            if (next_tab != settings_tab && ui_spec) PlayMenuSound(ui_spec->menu_sound_move);
            SelectSettingsTab(next_tab);
        }
    });
    ctor.BindEventCallback("set_subcat", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.size() < 2) return;
        int tab = std::clamp(args[0].Get<int>(), 1, 5);
        std::string cat = args[1].Get<Rml::String>();
        if (ui_spec && tab_subcats[tab] != cat) PlayMenuSound(ui_spec->menu_sound_move);
        char vname[16];
        std::snprintf(vname, sizeof(vname), "subcat_%d", tab);
        SetBound(tab_subcats[tab], cat, vname);
        tab_offsets[tab] = 0;
        if (tab == 4) {
            if (cat == "gamepad" || cat == "gyro") {
                SetBound(gp_tester_open, true, "gp_tester_open");
                RefreshGamepadStatus(true);
            } else if (cat == "mouse") {
                SetBound(gp_tester_open, false, "gp_tester_open");
            }
        }
        RebuildSettingsGroup(tab, true);
        if (tab >= 0 && tab < static_cast<int>(kSettingsTotalTabs) && settings_panes[tab]) {
            TriggerPaneEntrance(settings_panes[tab], 6.0f, 0.0f);
        }
        dirty_layout = true;
    });
    ctor.BindEventCallback("set_keybind_cat", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        SetBound(bind_capture_active, false, "bind_capture_active");
        std::string next_cat = args[0].Get<Rml::String>();
        if (ui_spec && keybind_cat != next_cat) PlayMenuSound(ui_spec->menu_sound_move);
        SetBound(keybind_cat, next_cat, "keybind_cat");
        keybind_offset = 0;
        RebuildKeyBinds();
        if (settings_panes[8]) TriggerPaneEntrance(settings_panes[8], 6.0f, 0.0f);
        dirty_layout = true;
    });
    ctor.BindEventCallback("start_keybind_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        size_t idx = static_cast<size_t>(keybind_offset) + static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx >= keybind_rows.size()) return;
        bind_capture_cmd = keybind_rows[idx].cmd;
        SetBound(bind_capture_label, keybind_rows[idx].label, "bind_capture_label");
        SetBound(bind_capture_active, true, "bind_capture_active");
        SyncKeyBindSlots();
        dirty_layout = true;
    });
    ctor.BindEventCallback("clear_keybind_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        size_t idx = static_cast<size_t>(keybind_offset) + static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx >= keybind_rows.size()) return;
        SetBound(bind_capture_active, false, "bind_capture_active");
        if (host.unbind_cmd) host.unbind_cmd(keybind_rows[idx].cmd);
        SetBound(status_notice, "Cleared bindings for " + keybind_rows[idx].label + ".", "status_notice");
        RebuildKeyBinds();
        dirty_layout = true;
    });
    ctor.BindEventCallback("launch_episode_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !host.exec_cmd) return;
        size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx >= episodes.size()) return;
        std::string cmd;
        if (cap_player_class_h2) {
            cmd += "set cl_playerclass " + std::to_string(std::clamp(player_h2_class_id, 1, 6)) + "; ";
        }
        cmd += "skill " + std::to_string(std::clamp(skill_level, 0, 3)) + "; deathmatch 0; coop 0; ";
        cmd += episodes[idx].command + "\n";
        host.exec_cmd(cmd.c_str());
        if (host.on_close_menu) host.on_close_menu();
    });
    ctor.BindEventCallback("toggle_dmflag", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        int bit = std::clamp(args[0].Get<int>(), 0, 30);
        int next = host_dmflags ^ (1 << bit);
        SyncDmFlagsFromInt(next);
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%d", next);
        SetCvar("dmflags", buf);
        SetBound(status_notice, "Updated dmflags = " + std::string(buf), "status_notice");
    });
    ctor.BindEventCallback("connect_fav_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !host.exec_cmd) return;
        size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx >= fav_entries.size()) return;
        std::string safe = SanitizeCmdArg(fav_entries[idx].second);
        if (!safe.empty()) {
            std::string cmd = "connect \"" + safe + "\"\n";
            host.exec_cmd(cmd.c_str());
            if (host.on_close_menu) host.on_close_menu();
        }
    });
    ctor.BindEventCallback("remove_fav_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx >= fav_entries.size()) return;
        char cvar_name[16];
        std::snprintf(cvar_name, sizeof(cvar_name), "adr%d", fav_entries[idx].first);
        SetCvar(cvar_name, "");
        SetBound(status_notice, std::string("Removed favorite server."), "status_notice");
        RefreshFavorites();
    });
    ctor.BindEventCallback("set_demo_speed", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        std::string sp = SanitizeCmdArg(args[0].Get<Rml::String>());
        if (!sp.empty()) {
            SetCvar("timescale", sp.c_str());
            SetBound(status_notice, "Demo speed: " + sp + "x", "status_notice");
        }
    });
    ctor.BindEventCallback("open_storage_folder", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (!args.empty()) {
            int idx = args[0].Get<int>();
            std::string msg = "Could not open folder.";
            if (host.open_storage_folder) host.open_storage_folder(idx, msg);
            SetBound(status_notice, msg, "status_notice");
        }
    });
    ctor.BindEventCallback("open_storage_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (slot >= storage_rows.size()) return;
        std::string msg = "Could not open folder.";
        if (host.open_storage_folder) host.open_storage_folder(storage_rows[slot].folder_index, msg);
        SetBound(status_notice, msg, "status_notice");
    });
    ctor.BindEventCallback("step_setting", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.size() >= 2) StepSetting(args[0].Get<Rml::String>(), args[1].Get<int>());
    });
    ctor.BindEventCallback("reset_setting", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (!args.empty()) ResetSetting(args[0].Get<Rml::String>());
    });
    ctor.BindEventCallback("step_setting_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.size() < 3) return;
        int group = std::clamp(args[0].Get<int>(), 0, static_cast<int>(kSettingsTabGroups) - 1);
        size_t idx = static_cast<size_t>(tab_offsets[group]) + static_cast<size_t>(std::max(0, args[1].Get<int>()));
        if (idx < tab_settings[group].size()) StepSetting(tab_settings[group][idx].key, args[2].Get<int>());
    });
    ctor.BindEventCallback("reset_setting_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.size() < 2) return;
        int group = std::clamp(args[0].Get<int>(), 0, static_cast<int>(kSettingsTabGroups) - 1);
        size_t idx = static_cast<size_t>(tab_offsets[group]) + static_cast<size_t>(std::max(0, args[1].Get<int>()));
        if (idx < tab_settings[group].size()) ResetSetting(tab_settings[group][idx].key);
    });
    ctor.BindEventCallback("launch_map_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !host.exec_cmd) return;
        size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (slot >= vis_maps.size()) return;
        std::string cmd;
        if (cap_player_class_h2) {
            cmd += "set cl_playerclass " + std::to_string(std::clamp(player_h2_class_id, 1, 6)) + "; ";
        }
        cmd += "deathmatch 0; map \"" + vis_maps[slot].bsp + "\"\n";
        host.exec_cmd(cmd.c_str());
        if (host.on_close_menu) host.on_close_menu();
    });
    ctor.BindEventCallback("preview_map_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (slot < vis_maps.size()) UpdateMapPreviewByBsp(vis_maps[slot].bsp, false);
    });
    ctor.BindEventCallback("select_server_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (slot >= vis_servers.size()) return;
        const auto &sv = vis_servers[slot];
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
        SyncServerSlots();
    });
    ctor.BindEventCallback("connect_server_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !host.exec_cmd) return;
        size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (slot >= vis_servers.size()) return;
        const auto &sv = vis_servers[slot];
        if (sv.address.empty()) return;
        for (unsigned char ch : sv.address) {
            if (ch <= 0x20u || ch >= 0x7fu || ch == ';' || ch == '"') return;
        }
        std::string cmd = "connect \"" + sv.address + "\"\n";
        host.exec_cmd(cmd.c_str());
        if (host.on_close_menu) host.on_close_menu();
    });
    ctor.BindEventCallback("play_demo_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !host.exec_cmd) return;
        size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (slot >= vis_demos.size()) return;
        std::string cmd = "demo \"" + vis_demos[slot].name + "\"\n";
        host.exec_cmd(cmd.c_str());
        if (host.on_close_menu) host.on_close_menu();
    });
    ctor.BindEventCallback("load_save_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !host.exec_cmd) return;
        size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if ((cap_career && !load_only) || slot >= vis_saves.size() || !vis_saves[slot].occupied) return;
        std::string cmd = "load \"" + vis_saves[slot].slot + "\"\n";
        host.exec_cmd(cmd.c_str());
        if (host.on_close_menu) host.on_close_menu();
    });
    ctor.BindEventCallback("write_save_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !host.exec_cmd) return;
        size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (load_only || idx >= vis_saves.size() || !vis_saves[idx].writable) return;
        const auto &sv = vis_saves[idx];
        if (sv.occupied) {
            save_modal_action = "overwrite";
            save_modal_slot = sv.slot;
            SetBound(save_modal_title, "Overwrite " + (sv.label.empty() ? sv.slot : sv.label) + "?", "save_modal_title");
            SetBound(save_modal_body, "Replace existing save \"" + sv.comment + "\" in slot '" + sv.slot + "'? Writes are atomic and protect against half-written corruption.", "save_modal_body");
            SetBound(save_modal_confirm_label, std::string("Overwrite"), "save_modal_confirm_label");
            SetBound(save_modal_open, true, "save_modal_open");
            auto dit = docs.find("saves");
            if (dit != docs.end() && dit->second) TriggerModalEntrance(dit->second);
            return;
        }
        std::string cmd = "save \"" + sv.slot + "\"\n";
        host.exec_cmd(cmd.c_str());
        if (host.on_close_menu) host.on_close_menu();
    });
    ctor.BindEventCallback("delete_save_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx >= vis_saves.size() || !vis_saves[idx].deletable) return;
        const auto &sv = vis_saves[idx];
        save_modal_action = "delete";
        save_modal_slot = sv.slot;
        SetBound(save_modal_title, "Delete " + (sv.label.empty() ? sv.slot : sv.label) + "?", "save_modal_title");
        SetBound(save_modal_body, "Permanently delete save \"" + sv.comment + "\" (" + sv.slot + ") from disk?", "save_modal_body");
        SetBound(save_modal_confirm_label, std::string("Delete"), "save_modal_confirm_label");
        SetBound(save_modal_open, true, "save_modal_open");
        auto dit = docs.find("saves");
        if (dit != docs.end() && dit->second) TriggerModalEntrance(dit->second);
    });
    ctor.BindEventCallback("load_mod_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !host.exec_cmd) return;
        size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (slot >= vis_mods.size()) return;
        std::string cmd = "mod_switch \"" + vis_mods[slot].dir + "\"\n";
        host.exec_cmd(cmd.c_str());
        RefreshCoreState();
    });
    ctor.BindEventCallback("set_skill", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (!args.empty() && skill_count > 0) {
            int s = std::clamp(args[0].Get<int>(), 0, skill_count - 1);
            SetBound(skill_level, s, "skill_level");
            RefreshSkillLabels();
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%d", s);
            SetCvar("skill", buf);
            UpdateShellPromptForScreen();
        }
    });
    ctor.BindEventCallback("set_maps_mode", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty()) return;
        std::string mode = args[0].Get<Rml::String>();
        if (mode != "all" && mode != "sp" && mode != "mp") mode = "all";
        if (mode != maps_mode_filter && ui_spec) PlayMenuSound(ui_spec->menu_sound_move);
        SetBound(maps_mode_filter, mode, "maps_mode_filter");
        maps_list.offset = 0;
        maps_filter_dirty = true;
        RebuildMapsWindow();
    });
    ctor.BindEventCallback("set_mp_tab", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (!args.empty()) {
            const int max_t = (cap_online_services && online_any_loaded) ? 3 : 2;
            int t = std::clamp(args[0].Get<int>(), 0, max_t);
            if (t != mp_tab && ui_spec) PlayMenuSound(ui_spec->menu_sound_move);
            SetBound(mp_tab, t, "mp_tab");
            if (t == 2) RefreshFavorites();
            if (t == 3 && cap_online_services && online_any_loaded) RefreshOnlineState(true);
            auto sh_it = shell_slots.find("multiplayer");
            if (sh_it != shell_slots.end() && sh_it->second.mp_panes[t]) {
                TriggerPaneEntrance(sh_it->second.mp_panes[t], 8.0f, 0.0f);
            }
        }
    });
    ctor.BindEventCallback("set_mods_tab", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (!args.empty()) {
            int t = std::clamp(args[0].Get<int>(), 0, (cap_online_services && online_has_addons) ? 1 : 0);
            if (t != mods_tab && ui_spec) PlayMenuSound(ui_spec->menu_sound_move);
            SetBound(mods_tab, t, "mods_tab");
            if (t == 1 && cap_online_services) {
                RefreshOnlineState(true);
            }
        }
    });
    ctor.BindEventCallback("join_online_lobby_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !cap_online_services) return;
        size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx < online_lobbies.size() && host.online_join_lobby_id) {
            if (host.online_join_lobby_id(online_lobbies[idx].lobby_id)) {
                SetBound(status_notice, "Joining lobby: " + online_lobbies[idx].server_name, "status_notice");
                RefreshOnlineState(true);
            } else {
                SetBound(status_notice, std::string("Unable to join lobby."), "status_notice");
            }
        }
    });
    ctor.BindEventCallback("mute_online_member_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !cap_online_services) return;
        size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx < online_members.size() && host.online_set_peer_muted && !online_members[idx].is_local) {
            bool next_mute = !online_members[idx].is_muted;
            if (host.online_set_peer_muted(online_members[idx].peer_id, next_mute)) {
                online_members[idx].is_muted = next_mute;
                SetBound(status_notice, (next_mute ? "Muted " : "Unmuted ") + online_members[idx].display_name, "status_notice");
                if (SyncOnlineMemberSlots()) dirty_layout = true;
            }
        }
    });
    ctor.BindEventCallback("kick_online_member_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !cap_online_services) return;
        size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx < online_members.size() && host.online_kick_member && online_is_host && !online_members[idx].is_local) {
            if (host.online_kick_member(online_members[idx].peer_id)) {
                SetBound(status_notice, "Removed " + online_members[idx].display_name + " from lobby.", "status_notice");
                RefreshOnlineState(true);
            }
        }
    });
    ctor.BindEventCallback("invite_online_friend_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !cap_online_services) return;
        size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx < online_friends.size() && host.online_invite_friend) {
            if (host.online_invite_friend(online_friends[idx].account_id)) {
                SetBound(status_notice, "Invited " + online_friends[idx].persona_name + ".", "status_notice");
            } else {
                SetBound(status_notice, std::string("Unable to send invite right now."), "status_notice");
            }
        }
    });
    ctor.BindEventCallback("join_online_friend_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !cap_online_services) return;
        size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx < online_friends.size() && !online_friends[idx].connect_string.empty()) {
            const std::string &cs = online_friends[idx].connect_string;
            if (cs.rfind("+connect_lobby ", 0) == 0 && host.online_join_lobby_id) {
                std::string lid = cs.substr(15);
                if (!lid.empty() && host.online_join_lobby_id(lid)) {
                    SetBound(status_notice, "Joining " + online_friends[idx].persona_name + "'s lobby...", "status_notice");
                    RefreshOnlineState(true);
                }
            } else if (host.exec_cmd) {
                std::string addr = cs;
                if (addr.rfind("+connect ", 0) == 0) addr = addr.substr(9);
                if (addr.find_first_of(";\n\r\"") == std::string::npos && !addr.empty()) {
                    std::string cmd = "connect \"" + addr + "\"\n";
                    host.exec_cmd(cmd.c_str());
                    if (host.on_close_menu) host.on_close_menu();
                }
            }
        }
    });
    ctor.BindEventCallback("download_online_addon_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.empty() || !cap_online_services) return;
        size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
        if (idx < online_addons.size() && host.online_download_addon && !online_addons[idx].installed) {
            if (host.online_download_addon(online_addons[idx].addon_id)) {
                SetBound(status_notice, "Downloading add-on: " + online_addons[idx].title, "status_notice");
                RefreshOnlineState(true);
            } else {
                SetBound(status_notice, std::string("Add-on download unavailable."), "status_notice");
            }
        }
    });
    ctor.BindEventCallback("step_host", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.size() < 2) return;
        StepHostField(args[0].Get<Rml::String>(), args[1].Get<int>());
    });
    ctor.BindEventCallback("step_player", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.size() >= 2) StepPlayer(args[0].Get<Rml::String>(), args[1].Get<int>());
    });
    ctor.BindEventCallback("scroll_list", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
        if (args.size() < 2) return;
        std::string which = args[0].Get<Rml::String>();
        int delta = args[1].Get<int>();
        if (which == "maps") { maps_list.offset += delta; RebuildMapsWindow(); }
        else if (which == "servers") { servers_list.offset += delta; RebuildServersWindow(); }
        else if (which == "demos") { demos_list.offset += delta; RebuildDemosWindow(); }
        else if (which == "keybinds") {
            keybind_offset += delta;
            SyncKeyBindSlots();
            dirty_layout = true;
        }
        else if (which == "settings") {
            int group = !settings_filter.empty() ? 0 : settings_tab;
            if (group >= 0 && group < static_cast<int>(kSettingsTabGroups)) {
                tab_offsets[group] += delta;
                SyncSettingsGroupSlots(group);
                dirty_layout = true;
            }
        }
    });

    model_handle = ctor.GetModelHandle();
}

void RmlRuntime::Impl::WarmupFontAtlas()
{
    if (!context || !fonts_loaded) return;
    static const char kWarmupRml[] =
        "<rml><head>"
        "<link type=\"text/template\" href=\"shell.rml\" />"
        "<style>"
        "body { font-family: \"fnTech2 UI\"; font-size: 15dp; color: #fff; }"
        ".s10b { font-size: 10dp; font-weight: bold; }"
        ".s105b { font-size: 10.5dp; font-weight: bold; }"
        ".s11b { font-size: 11dp; font-weight: bold; }"
        ".s115 { font-size: 11.5dp; }"
        ".s115b { font-size: 11.5dp; font-weight: bold; }"
        ".s12 { font-size: 12dp; }"
        ".s12b { font-size: 12dp; font-weight: bold; }"
        ".s125 { font-size: 12.5dp; }"
        ".s13 { font-size: 13dp; }"
        ".s135b { font-size: 13.5dp; font-weight: bold; }"
        ".s14 { font-size: 14dp; }"
        ".s14b { font-size: 14dp; font-weight: bold; }"
        ".s15 { font-size: 15dp; }"
        ".s15b { font-size: 15dp; font-weight: bold; }"
        ".s16b { font-size: 16dp; font-weight: bold; }"
        ".s17b { font-size: 17dp; font-weight: bold; }"
        ".s19b { font-size: 19dp; font-weight: bold; }"
        ".s22b { font-size: 22dp; font-weight: bold; }"
        ".s24b { font-size: 24dp; font-weight: bold; }"
        ".s25b { font-size: 25dp; font-weight: bold; }"
        ".s30b { font-size: 30dp; font-weight: bold; }"
        "</style></head><body>"
        "<div class=\"s10b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s105b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s11b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s115\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s115b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 &amp;-:/|&#8212;&#183;</div>"
        "<div class=\"s12\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s12b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s125\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s13\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s135b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s14\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s14b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s15\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s15b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s16b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&#8212;&#183;</div>"
        "<div class=\"s17b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 &amp;-:/|&#8212;&#183;</div>"
        "<div class=\"s19b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 &amp;-:/|&#8212;&#183;</div>"
        "<div class=\"s22b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 &amp;-:/|&#8212;&#183;</div>"
        "<div class=\"s24b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 &amp;-:/|&#8212;&#183;</div>"
        "<div class=\"s25b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 &amp;-:/|&#8212;&#183;</div>"
        "<div class=\"s30b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 &amp;-:/|&#8212;&#183;</div>"
        "</body></rml>";
    if (Rml::ElementDocument *wdoc = context->LoadDocumentFromMemory(kWarmupRml, "ui/_warmup.rml")) {
        wdoc->Show();
        context->Update();
        if (render_iface) render_iface->BeginFrame();
        context->Render();
        if (render_iface) render_iface->EndFrame();
        wdoc->Close();
        context->Update();
    }
}

void RmlRuntime::Impl::UpdateDpRatio()
{
    if (!context) return;
    float by_h = (height > 0) ? (static_cast<float>(height) / 720.0f) : 1.0f;
    float by_w = (width > 0) ? (static_cast<float>(width) / 1280.0f) : 1.0f;
    float base = std::min(by_h, by_w);
    float clamped = std::clamp(base, 0.75f, 3.0f);
    context->SetDensityIndependentPixelRatio(clamped);
}

void RmlRuntime::Impl::RunIdlePrefetch(double now_sec)
{
    if (!menu_open || !context) return;
    if ((now_sec - last_activity_sec) < kPrefetchIdleDelaySec) return;

    // Spread hidden page restyling over idle frames. Show always wins a
    // race with prefetch and applies the latest theme before taking focus.
    if (!pending_styles.empty()) {
        if (dirty_layout) return;
        ApplyDocumentStyle(pending_styles.begin()->first);
        return;
    }

    static const char *const kPrefetchOrder[] = {
        "settings", "campaigns", "multiplayer", "saves", "demos", "mods", "player"
    };
    const size_t n = sizeof(kPrefetchOrder) / sizeof(kPrefetchOrder[0]);
    if (file_iface && prefetch_cursor < n) {
        std::string next_path = std::string("ui/") + kPrefetchOrder[prefetch_cursor] + ".rml";
        if (prefetch_cursor + 1 < n) {
            std::string lookahead = std::string("ui/") + kPrefetchOrder[prefetch_cursor + 1] + ".rml";
            if (!file_iface->IsPrefetched(lookahead)) {
                file_iface->QueueAsyncPrefetch(lookahead);
            }
        }
        if (!file_iface->IsPrefetched(next_path)) {
            file_iface->QueueAsyncPrefetch(next_path);
            return;
        }
    }
    while (prefetch_cursor < n) {
        const char *name = kPrefetchOrder[prefetch_cursor++];
        if (docs.count(name) || fallback_screens.count(name)) continue;
        Rml::ElementDocument *doc = LoadOrGetDocument(name);
        if (doc) {
            doc->Hide();
            stats.prefetched_screens++;
        }
        return;
    }

    // Let the visible pane finish before starting any background work.
    // Build rows and compile geometry on separate ticks so layout can first
    // give the text and controls their final dimensions.
    if (active_screen == "settings" && !dirty_layout) {
        for (size_t g = 1; g < kSettingsTabGroups; ++g) {
            if (!tab_slots_inited[g]) {
                RebuildSettingsGroup(static_cast<int>(g), true);
                tab_geometry_pending[g] = tab_slots_inited[g];
                return;
            }
        }
        for (size_t g = 1; g < kSettingsTabGroups; ++g) {
            if (tab_geometry_pending[g]) {
                tab_geometry_pending[g] = false;
                render_iface->WarmSettingsPane(settings_panes[g]);
                return;
            }
        }
    }
}

/* =========================================================================
 * RmlRuntime public facade
 * ========================================================================= */

RmlRuntime::RmlRuntime(HostCallbacks host)
    : impl_(std::make_unique<Impl>())
{
    impl_->host = std::move(host);
    SettingsTx_Init(&impl_->tx);
}

RmlRuntime::~RmlRuntime()
{
    Shutdown();
}

bool RmlRuntime::Init(int width, int height, float dpi_scale)
{
    if (impl_->initialized) return true;
    impl_->width = std::max(width, 320);
    impl_->height = std::max(height, 240);
    impl_->dpi_scale = dpi_scale > 0.0f ? dpi_scale : 1.0f;

    impl_->sys_iface = std::make_unique<FnSystemInterface>(impl_->host);
    impl_->file_iface = std::make_unique<FnFileInterface>(impl_->host);
    impl_->render_iface = std::make_unique<FnRenderInterface>(impl_->host, impl_->stats);

    Rml::SetSystemInterface(impl_->sys_iface.get());
    Rml::SetFileInterface(impl_->file_iface.get());
    Rml::SetRenderInterface(impl_->render_iface.get());

    if (!Rml::Initialise()) {
        Shutdown();
        return false;
    }
    impl_->rml_global_init = true;

    impl_->sdf_instancer = std::make_unique<DecoratorSdfPanelInstancer>();
    Rml::Factory::RegisterDecoratorInstancer("sdf-panel", impl_->sdf_instancer.get());
    FnRenderInterface::RegisterSettingsPane();

    impl_->fonts_loaded = LoadProcessFontsIntoRml(&impl_->host);

    impl_->context = Rml::CreateContext("fntech2_ui", Rml::Vector2i(impl_->width, impl_->height));
    if (!impl_->context) {
        Shutdown();
        return false;
    }

    impl_->UpdateDpRatio();
    impl_->RegisterDataModel();
    // RefreshCoreState also synthesizes the theme needed by the warmup document.
    impl_->RefreshCoreState();
    impl_->ApplyDocumentStyle(nullptr);
    impl_->WarmupFontAtlas();

    impl_->con_osk = std::make_unique<RetainedConsoleOsk>(
        impl_->host,
        [this]() { if (impl_->render_iface) impl_->render_iface->BeginFrame(); },
        [this]() { if (impl_->render_iface) impl_->render_iface->EndFrame(); },
        [](const std::string &k) { return LookupSettingDesc(k); },
        [this]() { return impl_->ActivePromptStyleKey(); });
    impl_->con_osk->Init(impl_->width, impl_->height,
                         impl_->context->GetDensityIndependentPixelRatio(),
                         impl_->context);

    impl_->initialized = true;
    impl_->dirty_layout = true;
    return true;
}

void RmlRuntime::Shutdown()
{
    if (impl_->con_osk) {
        impl_->con_osk->Shutdown();
        impl_->con_osk.reset();
    }
    if (impl_->context) {
        impl_->pending_styles.clear();
        impl_->media_pending = false;
        for (auto &kv : impl_->docs) {
            if (kv.second) kv.second->Close();
        }
        impl_->docs.clear();
        if (impl_->hud_doc) {
            impl_->hud_doc->Close();
            impl_->hud_doc = nullptr;
            impl_->hud_dom = {};
        }
        impl_->context->Update();
        Rml::RemoveContext("fntech2_ui");
        impl_->context = nullptr;
    }
    impl_->ResetAllSlotCaches();
    impl_->model_handle = Rml::DataModelHandle();
    if (impl_->rml_global_init) {
        Rml::Shutdown();
        impl_->rml_global_init = false;
    }
    impl_->sdf_instancer.reset();
    impl_->anim_end_listener.reset();
    Rml::SetRenderInterface(nullptr);
    Rml::SetFileInterface(nullptr);
    Rml::SetSystemInterface(nullptr);
    impl_->render_iface.reset();
    impl_->file_iface.reset();
    impl_->sys_iface.reset();
    impl_->initialized = false;
    impl_->theme_initialized = false;
    impl_->applied_theme_sig.clear();
    impl_->defaults_seeded_for_profile = false;
    impl_->menu_open = false;
    impl_->active_screen.clear();
    impl_->screen_stack.clear();
    impl_->fonts_loaded = false;
    impl_->prefetch_cursor = 0;
    impl_->fallback_screens.clear();
}

bool RmlRuntime::IsInitialized() const { return impl_->initialized; }

void RmlRuntime::Resize(int width, int height, float dpi_scale)
{
    int w = std::max(width, 320);
    int h = std::max(height, 240);
    float d = dpi_scale > 0.0f ? dpi_scale : 1.0f;
    if (w == impl_->width && h == impl_->height && std::fabs(d - impl_->dpi_scale) < 1e-3f)
        return;

    impl_->width = w;
    impl_->height = h;
    impl_->hud_pref_poll_frames = 16;
    impl_->dpi_scale = d;
    if (impl_->context) {
        impl_->context->SetDimensions(Rml::Vector2i(w, h));
        impl_->UpdateDpRatio();
        impl_->ResetSlotBaselines();
        impl_->RefreshCoreState();
        impl_->dirty_layout = true;
        if (impl_->con_osk) {
            impl_->con_osk->Resize(w, h, impl_->context->GetDensityIndependentPixelRatio());
        }
    }
}

bool RmlRuntime::OpenScreen(const std::string &screen_name)
{
    if (!impl_->initialized) return false;
    if (impl_->cap_career && (screen_name == "multiplayer" || screen_name == "startserver" ||
        screen_name == "player" || screen_name == "mods" || screen_name == "demos"))
        return false;
    impl_->screen_stack.clear();
    impl_->SetBound(impl_->quit_modal_open, false, "quit_modal_open");
    impl_->SetBound(impl_->save_modal_open, false, "save_modal_open");
    if (impl_->cap_career) {
        std::string page = "main";
        if (screen_name == "campaigns" || screen_name == "career") page = "career";
        if (screen_name == "options" || screen_name == "credits" ||
            screen_name == "sound" || screen_name == "controls") page = screen_name;
        impl_->SetBound(impl_->career_page, page, "career_page");
        if (page != "main" || screen_name == "title" || screen_name == "quit") {
            impl_->SetBound(impl_->quit_modal_open, screen_name == "quit", "quit_modal_open");
            return impl_->SwitchScreen("title", false);
        }
        if (screen_name == "loadgame" || screen_name == "savegame" || screen_name == "saves") {
            const bool playing = impl_->host.is_in_game && impl_->host.is_in_game();
            impl_->SetBound(impl_->load_only, !playing || screen_name == "loadgame", "load_only");
            return impl_->SwitchScreen("saves", false);
        }
        if (screen_name == "video" || screen_name == "keys") {
            impl_->settings_tab = screen_name == "video" ? 1 : 8;
            impl_->SetBound(impl_->settings_filter, std::string(), "settings_filter");
            return impl_->SwitchScreen("settings", false);
        }
    }
    if (screen_name == "startserver") {
        impl_->SetBound(impl_->mp_tab, 1, "mp_tab");
        return impl_->SwitchScreen("multiplayer", false);
    }
    return impl_->SwitchScreen(screen_name, false);
}

void RmlRuntime::CloseMenu()
{
    if (!impl_->menu_open) return;
    for (auto &kv : impl_->docs) {
        if (kv.second && kv.second->IsVisible()) {
            kv.second->Hide();
        }
    }
    impl_->menu_open = false;
    impl_->hud_editor.active = false;
    impl_->active_screen.clear();
    impl_->screen_stack.clear();
    impl_->SetBound(impl_->quit_modal_open, false, "quit_modal_open");
    impl_->SetBound(impl_->save_modal_open, false, "save_modal_open");
    if (impl_->con_osk) impl_->con_osk->OnMenuClosed();
    impl_->dirty_layout = true;
}

bool RmlRuntime::IsMenuOpen() const { return impl_->menu_open; }
bool RmlRuntime::IsOpaque() const { return impl_->menu_open && (impl_->opaque_backing || impl_->high_contrast); }
std::string RmlRuntime::ActiveScreen() const { return impl_->active_screen; }

void RmlRuntime::Tick(double now_sec)
{
    if (!impl_->initialized || !impl_->context) return;
    if (impl_->sys_iface) impl_->sys_iface->SetClockSec(now_sec);

    impl_->stats.layout_passes = 0;
    impl_->stats.cpu_update_ms = 0.0;

    if (impl_->tx.awaiting_confirm) {
        presets_host_t ph = impl_->MakePresetsHost();
        uint64_t now_ms = static_cast<uint64_t>(now_sec * 1000.0);
        if (SettingsTx_Tick(&impl_->tx, now_ms, &ph)) {
            impl_->SetBound(impl_->status_notice, std::string("Display settings timed out and reverted."), "status_notice");
            impl_->RefreshScreenData(impl_->active_screen);
        } else {
            int rem = static_cast<int>(SettingsTx_RemainingSeconds(&impl_->tx, now_ms));
            impl_->SetBound(impl_->tx_countdown, rem, "tx_countdown");
        }
    }

    if (impl_->con_osk) {
        impl_->con_osk->Tick(now_sec, impl_->menu_open);
    }

    if (!impl_->menu_open) return;

    // Reset commands and changes from the console take effect outside RmlUi.
    if (impl_->cap_career && impl_->active_screen == "title" &&
        (impl_->career_page == "sound" || impl_->career_page == "controls") &&
        (impl_->last_career_refresh_sec < 0.0 || now_sec - impl_->last_career_refresh_sec >= 0.25)) {
        impl_->last_career_refresh_sec = now_sec;
        impl_->RefreshCareerControls();
    }

    if (impl_->settings_filter != impl_->prev_settings_filter) {
        impl_->RebuildSettingsRows();
    }
    if (impl_->maps_filter != impl_->prev_maps_filter) {
        impl_->prev_maps_filter = impl_->maps_filter;
        impl_->maps_list.offset = 0;
        impl_->maps_filter_dirty = true;
        impl_->RebuildMapsWindow();
    }
    if (impl_->servers_filter != impl_->prev_servers_filter) {
        impl_->prev_servers_filter = impl_->servers_filter;
        impl_->servers_list.offset = 0;
        impl_->servers_filter_dirty = true;
        impl_->servers_window_pending = false;
        impl_->last_servers_rebuild_sec = now_sec;
        impl_->RebuildServersWindow();
    } else if (impl_->servers_window_pending && impl_->active_screen == "multiplayer" &&
               (impl_->last_servers_rebuild_sec < 0.0 ||
                now_sec < impl_->last_servers_rebuild_sec ||
                now_sec - impl_->last_servers_rebuild_sec >= 0.075)) {
        impl_->servers_window_pending = false;
        impl_->last_servers_rebuild_sec = now_sec;
        impl_->RebuildServersWindow();
    }
    if (impl_->demos_filter != impl_->prev_demos_filter) {
        impl_->prev_demos_filter = impl_->demos_filter;
        impl_->demos_list.offset = 0;
        impl_->demos_filter_dirty = true;
        impl_->RebuildDemosWindow();
    }
    if (impl_->player_name != impl_->prev_player_name) {
        impl_->prev_player_name = impl_->player_name;
        impl_->SetCvar("name", impl_->player_name.c_str());
        impl_->UpdateShellPromptForScreen();
    }
    if (impl_->host_map != impl_->prev_host_map) {
        impl_->prev_host_map = impl_->host_map;
        impl_->UpdateMapPreviewByBsp(impl_->host_map, true);
    }
    if (impl_->host_hostname != impl_->prev_host_hostname) {
        impl_->prev_host_hostname = impl_->host_hostname;
        impl_->SetCvar("hostname", impl_->host_hostname.c_str());
    }

    if (impl_->active_screen == "settings" && impl_->settings_tab == 4 && impl_->gp_tester_open &&
        (now_sec - impl_->last_gp_poll_sec >= 0.05 || now_sec < impl_->last_gp_poll_sec)) {
        impl_->last_gp_poll_sec = now_sec;
        impl_->RefreshGamepadStatus(false);
    }

    if ((impl_->media_pending || !impl_->pending_styles.empty()) &&
        impl_->ApplyDocumentStyle(impl_->docs.at(impl_->active_screen)))
        impl_->last_activity_sec = now_sec;
    else
        impl_->RunIdlePrefetch(now_sec);

    bool editing_text = false;
    if (Rml::Element *foc = impl_->context->GetFocusElement()) {
        if (foc->GetTagName() == "input") editing_text = true;
    }
    double next_delay = impl_->context->GetNextUpdateDelay();
    bool rml_due = (next_delay <= 0.0);

    const bool needs_layout_update = (impl_->dirty_layout || impl_->pointer_down || editing_text);
    if (needs_layout_update || rml_due) {
        double t0 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : now_sec;
        impl_->context->Update();
        // Focus only after data-class-hidden has switched the visible page.
        const bool focus_page = impl_->career_focus_pending && impl_->active_screen == "title";
        if (focus_page) {
            impl_->career_focus_pending = false;
            impl_->UpdateShellPromptForScreen();
            std::string id = impl_->quit_modal_open ? "quit-cancel" :
                impl_->career_page != "main" ? impl_->career_page + "-first" :
                "title-cta-play";
            if (auto *target = impl_->docs.at("title")->GetElementById(id))
                target->Focus();
        }
        double t1 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : now_sec;
        impl_->stats.cpu_update_ms = (t1 - t0) * 1000.0;
        /* Pure visual opacity/transform animations do not trigger RmlUi layout reflow;
         * only attribute layout_passes when layout or interactive state was dirtied. */
        if (needs_layout_update) {
            impl_->stats.layout_passes = 1;
        }
        // Apply the focus style next frame even when there is no page animation.
        impl_->dirty_layout = focus_page;
    }
}

void RmlRuntime::RenderMenu()
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open) return;

    if ((impl_->media_pending || !impl_->pending_styles.empty()) &&
        impl_->ApplyDocumentStyle(impl_->docs.at(impl_->active_screen)))
        impl_->context->Update();

    if (impl_->hud_doc && impl_->hud_doc->IsVisible()) {
        impl_->hud_doc->Hide();
        impl_->context->Update();
    }

    impl_->render_iface->BeginFrame();
    double t0 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    impl_->context->Render();
    impl_->render_iface->EndFrame();
    double t1 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    impl_->stats.cpu_render_ms = (t1 - t0) * 1000.0;
}

// Keep layout parsing and class construction off the per-frame path. Only
// changes to the resolved placements require rearranging the HUD elements.
bool RmlRuntime::Impl::RefreshHudPreferences()
{
    hud_pref_poll_frames = 0;
    auto &hd = hud_dom;
    auto pref = [this](const char *key, const char *fallback) {
        return ToLowerAscii(GetCvar(key, fallback));
    };
    hd.aspect = pref("scr_hud_aspect", "auto");
    const auto mode = pref("ui_hud_mode", "modern");
    const auto layout = pref("ui_hud_layout", "auto");
    const auto font = pref("ui_hud_font", "modern");
    const auto bg = pref("ui_hud_bg", "themed");
    const auto accent = pref("ui_hud_accent", "auto");
    const auto bars = pref("ui_hud_bar_style", "auto");
    hd.bars_enabled = bars != "off" && std::atoi(GetCvar("ui_hud_bars", "1").c_str()) != 0;
    hd.show_extras = std::atoi(GetCvar("ui_hud_show_extras", "1").c_str()) != 0;
    hd.minimal = mode == "minimal";
    hd.competitive = mode == "competitive";
    hd.compact = !hd.competitive && layout == "compact";
    const float scale = static_cast<float>(std::atof(GetCvar("ui_hud_scale", "1.0").c_str()));
    hd.scale = std::isfinite(scale) && scale > 0.1f ? std::clamp(scale, 0.75f, 1.5f) : 1.0f;

    const auto pkey = ToLowerAscii(profile_key);
    HudLayoutPlan plan = BuildDefaultHudPlan(layout, mode, pkey, GetCvar("ui_chat_pos", "auto"));
    const bool centered = plan.At(HudWidgetId::Vitals).zone == HudZone::BottomCenter;
    ApplyHudCustomString(plan, GetCvar("ui_hud_custom"));
    const bool plan_changed = !hd.bound || hd.plan.widgets != plan.widgets;
    hd.plan = plan;

    std::string classes;
    classes.reserve(192);
    classes = "hud-root";
    classes += hd.minimal ? " hud-mode-minimal" :
               hd.competitive ? " hud-mode-competitive" : " hud-mode-modern";
    classes += hd.compact ? " hud-layout-compact" :
               centered ? " hud-layout-centered" : " hud-layout-split";

    if (font == "modern_mono" || font == "mono")       classes += " hud-font-mono";
    else if (font == "classic")                        classes += " hud-font-classic";
    else if (font == "retro_pixel" || font == "pixel") classes += " hud-font-pixel";
    else if (font == "custom")                         classes += " hud-font-custom";
    else                                               classes += " hud-font-modern";

    if (bg == "glass" || bg == "minimal" || bg == "solid")
        classes += " hud-bg-" + bg;
    else
        classes += " hud-bg-themed";

    if (pkey == "gravitybone" || pkey == "tfol")             classes += " hud-family-blendo";
    else if (active_theme.family == FNTECH2_UI_FAMILY_GOTHIC) classes += " hud-family-gothic";
    else if (active_theme.family == FNTECH2_UI_FAMILY_NOIR_CYBER) classes += " hud-family-noir";
    else if (active_theme.family == FNTECH2_UI_FAMILY_TACTICAL) classes += " hud-family-tactical";
    else if (active_theme.family == FNTECH2_UI_FAMILY_ARCADE_INDIE) classes += " hud-family-arcade";
    else classes += " hud-family-industrial";

    if (hd.scale <= 0.80f)      classes += " hud-scale-75";
    else if (hd.scale <= 0.92f) classes += " hud-scale-85";
    else if (hd.scale >= 1.38f) classes += " hud-scale-150";
    else if (hd.scale >= 1.20f) classes += " hud-scale-125";
    else if (hd.scale >= 1.08f) classes += " hud-scale-115";
    else                        classes += " hud-scale-100";

    if (accent == "amber" || accent == "cyan" || accent == "emerald" || accent == "crimson" ||
        accent == "gold" || accent == "violet" || accent == "ice")
        classes += " hud-accent-" + accent;
    else
        classes += " hud-accent-auto";

    if (!hd.bars_enabled)         classes += " hud-bars-off hud-no-bars";
    else if (bars == "thick")     classes += " hud-bars-thick";
    else if (bars == "segmented") classes += " hud-bars-segmented";
    else                          classes += " hud-bars-slim";

    if (hd.root && hd.last_root_cls != classes) {
        hd.root->SetAttribute("class", classes);
        hd.last_root_cls = std::move(classes);
        dirty_layout = true;
    }
    return plan_changed;
}

void RmlRuntime::RenderHud(const HudSnapshot &hud)
{
    if (!impl_->initialized || !impl_->context || impl_->menu_open || !hud.show_hud)
        return;

    auto set_plain_text = [](Rml::Element *el, const std::string &txt) {
        if (!el) return;
        if (el->GetNumChildren() == 1) {
            if (auto *tn = dynamic_cast<Rml::ElementText *>(el->GetFirstChild())) {
                tn->SetText(txt);
                return;
            }
        }
        while (Rml::Element *child = el->GetFirstChild()) {
            el->RemoveChild(child);
        }
        if (Rml::ElementDocument *doc = el->GetOwnerDocument()) {
            if (auto node = doc->CreateTextNode(txt)) {
                el->AppendChild(std::move(node));
            }
        }
    };

    auto set_hidden = [](Rml::Element *el, bool hidden) {
        if (el) el->SetClass("hidden", hidden);
    };

    if (!impl_->hud_doc) {
        impl_->hud_doc = impl_->context->LoadDocument("ui/hud.rml");
        if (!impl_->hud_doc) return;
        impl_->hud_dom = {};
        impl_->dirty_layout = true;
    }
    impl_->ApplyDocumentStyle(impl_->hud_doc);
    if (!impl_->hud_doc->IsVisible()) {
        impl_->hud_doc->Show();
        impl_->dirty_layout = true;
    }

    auto &hd = impl_->hud_dom;
    if (!hd.bound) {
        auto *doc = impl_->hud_doc;
        hd.root          = doc->GetElementById("hud-root");
        hd.row_mid       = doc->GetElementById("hud-row-mid");
        static const char *const kZoneIds[static_cast<size_t>(HudZone::Count)] = {
            "hud-zone-tl", "hud-zone-tc", "hud-zone-tr",
            "hud-zone-ml", "hud-zone-mr",
            "hud-zone-bl", "hud-zone-bc", "hud-zone-br"
        };
        for (size_t i = 0; i < static_cast<size_t>(HudZone::Count); ++i)
            hd.zone[i] = doc->GetElementById(kZoneIds[i]);
        static const char *const kWidgetIds[static_cast<size_t>(HudWidgetId::Count)] = {
            "hud-w-vitals", "hud-w-ammo", "hud-w-map", "hud-w-telemetry",
            "hud-w-banner", "hud-w-chat", "hud-centerprint-wrap", "hud-w-extras", "hud-w-subtitles"
        };
        for (size_t i = 0; i < static_cast<size_t>(HudWidgetId::Count); ++i)
            hd.widget[i] = doc->GetElementById(kWidgetIds[i]);
        hd.vitals_pair   = doc->GetElementById("hud-vitals-pair");
        hd.wb_spacer     = doc->GetElementById("hud-wb-spacer");
        hd.map_chip      = doc->GetElementById("hud-map-chip");
        hd.stealth_wrap  = doc->GetElementById("hud-stealth-wrap");
        hd.stealth_lbl   = doc->GetElementById("hud-stealth-lbl");
        hd.stealth_pct   = doc->GetElementById("hud-stealth-pct");
        hd.stealth_fill  = doc->GetElementById("hud-stealth-fill");
        hd.sidekick[0]   = doc->GetElementById("hud-sidekick-0");
        hd.sidekick[1]   = doc->GetElementById("hud-sidekick-1");
        hd.banner_wrap   = doc->GetElementById("hud-banner-wrap");
        hd.banner_1      = doc->GetElementById("hud-banner-1");
        hd.banner_2      = doc->GetElementById("hud-banner-2");
        hd.boss_wrap     = doc->GetElementById("hud-boss-wrap");
        hd.boss_name     = doc->GetElementById("hud-boss-name");
        hd.boss_val      = doc->GetElementById("hud-boss-val");
        hd.boss_fill     = doc->GetElementById("hud-boss-fill");
        hd.telem_row     = doc->GetElementById("hud-telem-row");
        hd.telem_clock   = doc->GetElementById("hud-telem-clock");
        hd.telem_speed   = doc->GetElementById("hud-telem-speed");
        hd.telem_ping    = doc->GetElementById("hud-telem-ping");
        hd.telem_fps     = doc->GetElementById("hud-telem-fps");
        hd.telem_kills   = doc->GetElementById("hud-telem-kills");
        hd.extra_tr      = doc->GetElementById("hud-extra-top-right");
        hd.now_playing   = doc->GetElementById("hud-now-playing");
        hd.cp_wrap       = doc->GetElementById("hud-centerprint-wrap");
        hd.cp_text       = doc->GetElementById("hud-centerprint-text");
        hd.subtitles     = doc->GetElementById("hud-subtitles");
        for (int i = 0; i < 4; ++i) {
            char id[24];
            std::snprintf(id, sizeof(id), "hud-sub-%d", i);
            hd.sub_line[i] = doc->GetElementById(id);
        }
        hd.dlg_panel     = doc->GetElementById("hud-dialogue-panel");
        hd.dlg_speaker   = doc->GetElementById("hud-dialogue-speaker");
        hd.dlg_line1     = doc->GetElementById("hud-dialogue-line1");
        hd.dlg_line2     = doc->GetElementById("hud-dialogue-line2");
        hd.interact_pill = doc->GetElementById("hud-interact-pill");
        hd.extras_row    = doc->GetElementById("hud-extras-row");
        for (int i = 0; i < 6; ++i) {
            char id[24];
            std::snprintf(id, sizeof(id), "hud-badge-%d", i);
            hd.badge[i] = doc->GetElementById(id);
        }
        hd.weapon_line   = doc->GetElementById("hud-weapon-line");
        hd.party_dock    = doc->GetElementById("hud-party-dock");
        for (int i = 0; i < 3; ++i) {
            char id[32];
            std::snprintf(id, sizeof(id), "hud-party-%d", i);          hd.party_card[i]     = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-party-name-%d", i);     hd.party_name[i]     = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-party-lvl-%d", i);      hd.party_lvl[i]      = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-party-hp-fill-%d", i);  hd.party_hp_fill[i]  = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-party-hp-val-%d", i);   hd.party_hp_val[i]   = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-party-nrg-fill-%d", i); hd.party_nrg_fill[i] = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-party-nrg-val-%d", i);  hd.party_nrg_val[i]  = doc->GetElementById(id);
        }
        hd.bottom_dock   = hd.vitals_pair;
        hd.group_left    = doc->GetElementById("hud-group-left");
        hd.group_right   = doc->GetElementById("hud-group-right");
        for (int i = 0; i < FNTECH2_UI_MAX_HUD_SLOTS; ++i) {
            char id[32];
            std::snprintf(id, sizeof(id), "hud-slot-%d", i);      hd.slot_card[i] = doc->GetElementById(id);
            hd.last_slot_vis[i] = hd.slot_card[i] && !hd.slot_card[i]->IsClassSet("hidden");
            std::snprintf(id, sizeof(id), "hud-slot-lbl-%d", i);  hd.slot_lbl[i]  = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-slot-val-%d", i);  hd.slot_val[i]  = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-slot-sub-%d", i);  hd.slot_sub[i]  = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-slot-bar-%d", i);  hd.slot_bar[i]  = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-slot-fill-%d", i); hd.slot_fill[i] = doc->GetElementById(id);
        }
        hd.chat_box          = doc->GetElementById("hud-chat-box");
        hd.chat_head         = doc->GetElementById("hud-chat-head");
        hd.chat_head_lbl     = doc->GetElementById("hud-chat-head-lbl");
        hd.chat_head_hint    = doc->GetElementById("hud-chat-head-hint");
        hd.chat_scroll_track = doc->GetElementById("hud-chat-scroll-track");
        hd.chat_scroll_fill  = doc->GetElementById("hud-chat-scroll-fill");
        for (int i = 0; i < kHudMaxChatLines; ++i) {
            char id[32];
            std::snprintf(id, sizeof(id), "hud-chat-row-%d", i); hd.chat_row[i] = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-chat-ts-%d", i);  hd.chat_ts[i]  = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-chat-tag-%d", i); hd.chat_tag[i] = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-chat-spk-%d", i); hd.chat_spk[i] = doc->GetElementById(id);
            std::snprintf(id, sizeof(id), "hud-chat-msg-%d", i); hd.chat_msg[i] = doc->GetElementById(id);
        }
        hd.chat_in_wrap  = doc->GetElementById("hud-chat-input-wrap");
        hd.chat_in_mode  = doc->GetElementById("hud-chat-in-mode");
        hd.chat_in_pre   = doc->GetElementById("hud-chat-in-pre");
        hd.chat_in_caret = doc->GetElementById("hud-chat-in-caret");
        hd.chat_in_post  = doc->GetElementById("hud-chat-in-post");
        hd.chat_in_ph    = doc->GetElementById("hud-chat-in-ph");
    }

    const bool poll = !hd.bound || ++impl_->hud_pref_poll_frames >= 16u;
    const bool plan_changed = poll && impl_->RefreshHudPreferences();
    hd.bound = true;
    const auto &plan = hd.plan;
    const bool is_minimal = hd.minimal;
    const bool is_competitive = hd.competitive;
    if (plan_changed) {
        auto reparent_to = [](Rml::Element *child, Rml::Element *target) {
            // A returning widget must precede its lower-priority siblings even
            // when those siblings never left the zone.
            if (!child || !target || target->GetLastChild() == child) return;
            Rml::Element *old_p = child->GetParentNode();
            if (!old_p) return;
            if (Rml::ElementPtr moved = old_p->RemoveChild(child)) {
                target->AppendChild(std::move(moved));
            }
        };
        auto apply_wscale = [](Rml::Element *el, int pct) {
            if (!el) return;
            el->SetClass("hud-wscale-80",  pct == 80);
            el->SetClass("hud-wscale-90",  pct == 90);
            el->SetClass("hud-wscale-110", pct == 110);
            el->SetClass("hud-wscale-125", pct == 125);
        };

        const bool pair_vitals_ammo =
            (plan.At(HudWidgetId::Vitals).zone == plan.At(HudWidgetId::Ammo).zone) &&
            hd.vitals_pair != nullptr;
        const HudZone pair_zone = plan.At(HudWidgetId::Vitals).zone;
        set_hidden(hd.vitals_pair, !pair_vitals_ammo);

        static constexpr HudWidgetId kTopOrder[] = {
            HudWidgetId::Map, HudWidgetId::Banner, HudWidgetId::Telemetry,
            HudWidgetId::Extras, HudWidgetId::Chat, HudWidgetId::Vitals,
            HudWidgetId::Ammo, HudWidgetId::Subtitles
        };
        static constexpr HudWidgetId kBotOrder[] = {
            HudWidgetId::Subtitles, HudWidgetId::Chat, HudWidgetId::Extras,
            HudWidgetId::Telemetry, HudWidgetId::Vitals, HudWidgetId::Ammo
        };

        for (int zi = 0; zi < static_cast<int>(HudZone::Count); ++zi) {
            HudZone z = static_cast<HudZone>(zi);
            Rml::Element *z_el = hd.zone[zi];
            if (!z_el) continue;
            const bool is_bottom = (z == HudZone::BottomLeft || z == HudZone::BottomCenter || z == HudZone::BottomRight);
            const HudWidgetId *order = is_bottom ? kBotOrder : kTopOrder;
            const size_t n_ord = is_bottom ? (sizeof(kBotOrder) / sizeof(kBotOrder[0]))
                                           : (sizeof(kTopOrder) / sizeof(kTopOrder[0]));
            bool placed_pair = false;
            for (size_t oi = 0; oi < n_ord; ++oi) {
                HudWidgetId wid = order[oi];
                if (wid == HudWidgetId::Centerprint) continue;
                const auto &wp = plan.At(wid);
                if (wp.zone != z) continue;
                Rml::Element *w_el = hd.widget[static_cast<size_t>(wid)];
                if (!w_el) continue;
                apply_wscale(w_el, wp.scale_pct);
                if (pair_vitals_ammo && (wid == HudWidgetId::Vitals || wid == HudWidgetId::Ammo)) {
                    if (!placed_pair && pair_zone == z) {
                        reparent_to(hd.vitals_pair, z_el);
                        placed_pair = true;
                    }
                    reparent_to(w_el, hd.vitals_pair);
                } else {
                    reparent_to(w_el, z_el);
                }
            }
            if (z == HudZone::BottomCenter && hd.wb_spacer) {
                reparent_to(hd.wb_spacer, z_el);
            }
        }
        const bool cp_bot = (plan.At(HudWidgetId::Centerprint).zone == HudZone::BottomCenter);
        if (hd.cp_wrap && cp_bot != hd.last_cp_bottom) {
            hd.last_cp_bottom = cp_bot;
            hd.cp_wrap->SetClass("hud-cp-bottom", cp_bot);
        }
        apply_wscale(hd.cp_wrap, plan.At(HudWidgetId::Centerprint).scale_pct);
        impl_->dirty_layout = true;
    }

    const bool w_vis_vitals = plan.At(HudWidgetId::Vitals).visible;
    const bool w_vis_ammo   = plan.At(HudWidgetId::Ammo).visible;
    const bool w_vis_map    = plan.At(HudWidgetId::Map).visible;
    const bool w_vis_telem  = plan.At(HudWidgetId::Telemetry).visible;
    const bool w_vis_banner = plan.At(HudWidgetId::Banner).visible;
    const bool w_vis_chat   = plan.At(HudWidgetId::Chat).visible;
    const bool w_vis_cp     = plan.At(HudWidgetId::Centerprint).visible;
    const bool w_vis_extras = plan.At(HudWidgetId::Extras).visible;
    const bool w_vis_subs   = plan.At(HudWidgetId::Subtitles).visible;

    /* Safe-zone + ultrawide HUD aspect + right weapon bar + demo progress bar padding */
    aspect_crop_rect_t hr = Aspect_CalcHudViewportRect(
        impl_->width, impl_->height, hd.aspect.c_str());
    const float dpr = std::max(impl_->context ? impl_->context->GetDensityIndependentPixelRatio() : impl_->dpi_scale, 0.25f);
    const float safe_frac = std::clamp(hud.safe_zone_frac >= 0.0f ? hud.safe_zone_frac : 0.02f, 0.0f, 0.25f);
    const int aspect_x_dp = std::max(0, static_cast<int>(std::lround(hr.x / dpr)));
    const int safe_x_dp   = static_cast<int>(std::lround((hr.width * safe_frac) / dpr));
    const int safe_y_dp   = static_cast<int>(std::lround((hr.height * safe_frac) / dpr));
    const int demo_b_dp   = (hud.demo_bar_h_px > 0)
        ? (static_cast<int>(std::lround(hud.demo_bar_h_px / dpr)) + 8)
        : 0;
    const int wb_right_dp = (hud.weapon_bar_right_px > 0)
        ? (static_cast<int>(std::lround(hud.weapon_bar_right_px / dpr)) + 6)
        : 0;
    const int base_x = is_competitive ? 14 : 18;
    const int base_y = is_competitive ? 10 : 14;
    const int pad_l = base_x + aspect_x_dp + safe_x_dp;
    const int pad_r = base_x + aspect_x_dp + safe_x_dp;
    const int pad_t = base_y + safe_y_dp;
    const int pad_b = base_y + safe_y_dp + demo_b_dp;

    if (hd.row_mid && wb_right_dp != hd.last_wb_right_dp) {
        hd.last_wb_right_dp = wb_right_dp;
        if (wb_right_dp > 0) {
            char rbuf[32];
            std::snprintf(rbuf, sizeof(rbuf), "%ddp", wb_right_dp);
            hd.row_mid->SetProperty("padding-right", rbuf);
        } else {
            hd.row_mid->RemoveProperty("padding-right");
        }
        impl_->dirty_layout = true;
    }

    if (hd.root && (pad_l != hd.last_pad_l_dp || pad_r != hd.last_pad_r_dp ||
                    pad_t != hd.last_pad_t_dp || pad_b != hd.last_pad_b_dp)) {
        hd.last_pad_l_dp = pad_l;
        hd.last_pad_r_dp = pad_r;
        hd.last_pad_t_dp = pad_t;
        hd.last_pad_b_dp = pad_b;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%ddp", pad_l); hd.root->SetProperty("padding-left", buf);
        std::snprintf(buf, sizeof(buf), "%ddp", pad_r); hd.root->SetProperty("padding-right", buf);
        std::snprintf(buf, sizeof(buf), "%ddp", pad_t); hd.root->SetProperty("padding-top", buf);
        std::snprintf(buf, sizeof(buf), "%ddp", pad_b); hd.root->SetProperty("padding-bottom", buf);
        impl_->dirty_layout = true;
    }

    /* Unified HUD opacity from scr_alpha (forced opaque in high-contrast mode) */
    const float raw_alpha = (hud.hud_alpha > 0.0f) ? std::clamp(hud.hud_alpha, 0.15f, 1.0f) : 1.0f;
    const float eff_alpha = impl_->high_contrast ? 1.0f : raw_alpha;
    const int alpha_q = static_cast<int>(std::lround(eff_alpha * 100.0f));
    if (hd.root && alpha_q != hd.last_alpha_q) {
        hd.last_alpha_q = alpha_q;
        if (alpha_q >= 100) {
            hd.root->RemoveProperty("opacity");
        } else {
            char obuf[16];
            std::snprintf(obuf, sizeof(obuf), "%.2f", static_cast<float>(alpha_q) * 0.01f);
            hd.root->SetProperty("opacity", obuf);
        }
        impl_->dirty_layout = true;
    }

    /* 1. Top-Left: Map label, SoF Stealth/Noise meter, Daikatana/Kingpin Sidekicks */
    const bool show_map = w_vis_map && !hud.map_label.empty();
    const std::string want_map = show_map ? hud.map_label : std::string();
    if (hd.last_map_text != want_map) {
        hd.last_map_text = want_map;
        set_plain_text(hd.map_chip, want_map);
        impl_->dirty_layout = true;
    }
    if (show_map != hd.last_map_vis) {
        hd.last_map_vis = show_map;
        set_hidden(hd.map_chip, !show_map);
        impl_->dirty_layout = true;
    }

    const bool show_stealth = w_vis_extras && hd.show_extras && !is_minimal &&
                              hud.stealth_frac >= 0.0f && !hud.stealth_label.empty();
    if (show_stealth != hd.last_stealth_vis) {
        hd.last_stealth_vis = show_stealth;
        set_hidden(hd.stealth_wrap, !show_stealth);
        impl_->dirty_layout = true;
    }
    if (show_stealth) {
        if (hd.last_stealth_lbl != hud.stealth_label) {
            hd.last_stealth_lbl = hud.stealth_label;
            set_plain_text(hd.stealth_lbl, hud.stealth_label);
            impl_->dirty_layout = true;
        }
        int spct = std::clamp(static_cast<int>(std::lround(hud.stealth_frac * 100.0f)), 0, 100);
        if (spct != hd.last_stealth_pct) {
            hd.last_stealth_pct = spct;
            char pbuf[16];
            std::snprintf(pbuf, sizeof(pbuf), "%d%%", spct);
            set_plain_text(hd.stealth_pct, pbuf);
            if (hd.stealth_fill) {
                hd.stealth_fill->SetProperty("width", pbuf);
                hd.stealth_fill->SetProperty("background-color",
                    spct >= 70 ? "#ef4444" : (spct >= 38 ? "#f59e0b" : "#4ade80"));
            }
            impl_->dirty_layout = true;
        }
    }

    int visible_sidekicks = 0;
    for (int i = 0; i < 2; ++i) {
        const std::string want = (w_vis_extras && hd.show_extras && !is_minimal) ? hud.sidekick_lines[i] : std::string();
        if (!want.empty()) ++visible_sidekicks;
        if (hd.last_sidekick[i] != want) {
            hd.last_sidekick[i] = want;
            set_plain_text(hd.sidekick[i], want);
            set_hidden(hd.sidekick[i], want.empty());
            impl_->dirty_layout = true;
        }
    }

    /* Forward top-left HUD clearance and notify ownership to retained console notify */
    if (impl_->con_osk) {
        int tl_h = 0;
        if (show_map && plan.At(HudWidgetId::Map).zone == HudZone::TopLeft) tl_h += 30;
        if (show_stealth && plan.At(HudWidgetId::Extras).zone == HudZone::TopLeft) tl_h += 44;
        if (plan.At(HudWidgetId::Extras).zone == HudZone::TopLeft) tl_h += visible_sidekicks * 28;
        impl_->con_osk->SetHudNotifyInsets(pad_l, pad_t + (tl_h > 0 ? (tl_h + 4) : 0),
                                           hud.hud_owns_notify && w_vis_chat);
    }

    /* 2. Top-Center: Match/Siege/Score Banner & Boss Health Bar */
    const bool show_banner = w_vis_banner && !hud.banner_line1.empty();
    if (show_banner != hd.last_banner_vis) {
        hd.last_banner_vis = show_banner;
        set_hidden(hd.banner_wrap, !show_banner);
        impl_->dirty_layout = true;
    }
    if (show_banner) {
        if (hd.last_banner_1 != hud.banner_line1) {
            hd.last_banner_1 = hud.banner_line1;
            set_plain_text(hd.banner_1, hud.banner_line1);
            impl_->dirty_layout = true;
        }
        if (hd.last_banner_2 != hud.banner_line2) {
            hd.last_banner_2 = hud.banner_line2;
            set_plain_text(hd.banner_2, hud.banner_line2);
            set_hidden(hd.banner_2, hud.banner_line2.empty());
            impl_->dirty_layout = true;
        }
    }

    const bool show_boss = w_vis_banner && !hud.boss_name.empty() && hud.boss_frac >= 0.0f;
    if (show_boss != hd.last_boss_vis) {
        hd.last_boss_vis = show_boss;
        set_hidden(hd.boss_wrap, !show_boss);
        impl_->dirty_layout = true;
    }
    if (show_boss) {
        if (hd.last_boss_name != hud.boss_name) {
            hd.last_boss_name = hud.boss_name;
            set_plain_text(hd.boss_name, hud.boss_name);
            impl_->dirty_layout = true;
        }
        if (hd.last_boss_val != hud.boss_value_text) {
            hd.last_boss_val = hud.boss_value_text;
            set_plain_text(hd.boss_val, hud.boss_value_text);
            set_hidden(hd.boss_val, hud.boss_value_text.empty());
            impl_->dirty_layout = true;
        }
        int bpct = std::clamp(static_cast<int>(std::lround(hud.boss_frac * 100.0f)), 0, 100);
        if (bpct != hd.last_boss_pct) {
            hd.last_boss_pct = bpct;
            if (hd.boss_fill) {
                char pbuf[16];
                std::snprintf(pbuf, sizeof(pbuf), "%d%%", bpct);
                hd.boss_fill->SetProperty("width", pbuf);
            }
            impl_->dirty_layout = true;
        }
    }

    /* 3. Top-Right: Telemetry cluster (honoring user cvars, with legacy fallback for direct unit tests) */
    const bool has_structured_telem =
        !hud.telem_fps.empty() || !hud.telem_speed.empty() || !hud.telem_timer.empty() ||
        !hud.telem_kills.empty() || !hud.telem_net.empty() || hud.slot_rich_count > 0;
    char buf[48];
    std::string want_fps;
    std::string want_clock;
    std::string want_speed;
    std::string want_ping;
    std::string want_kills;
    std::string ping_tone = "hud-chip";

    if (has_structured_telem) {
        want_fps   = hud.telem_fps;
        want_clock = !hud.telem_timer.empty() ? hud.telem_timer : (is_competitive ? hud.clock_label : std::string());
        want_speed = hud.telem_speed;
        want_ping  = hud.telem_net;
        want_kills = hud.telem_kills;
        if (hud.telem_net_tone == "ok")          ping_tone = "hud-chip hud-chip-ok";
        else if (hud.telem_net_tone == "warn")   ping_tone = "hud-chip hud-chip-warn";
        else if (hud.telem_net_tone == "danger") ping_tone = "hud-chip hud-chip-danger";
    } else {
        /* Backwards-compatible fallback for synthetic HudSnapshot tests */
        if (hud.fps > 0) {
            std::snprintf(buf, sizeof(buf), "%d FPS", hud.fps);
            want_fps = buf;
        }
        if (is_competitive) {
            want_clock = hud.clock_label;
            if (hud.speed_ups >= 0) {
                std::snprintf(buf, sizeof(buf), "%d ups", hud.speed_ups);
                want_speed = buf;
            }
            if (hud.ping_ms >= 0) {
                std::snprintf(buf, sizeof(buf), "%d ms", hud.ping_ms);
                want_ping = buf;
            }
        }
    }

    if (hd.last_telem_fps_txt != want_fps) {
        hd.last_telem_fps_txt = want_fps;
        set_plain_text(hd.telem_fps, want_fps);
        impl_->dirty_layout = true;
    }
    if (hd.last_telem_clock_txt != want_clock) {
        hd.last_telem_clock_txt = want_clock;
        set_plain_text(hd.telem_clock, want_clock);
        impl_->dirty_layout = true;
    }
    if (hd.last_telem_speed_txt != want_speed) {
        hd.last_telem_speed_txt = want_speed;
        set_plain_text(hd.telem_speed, want_speed);
        impl_->dirty_layout = true;
    }
    if (hd.last_telem_ping_txt != want_ping) {
        hd.last_telem_ping_txt = want_ping;
        set_plain_text(hd.telem_ping, want_ping);
        impl_->dirty_layout = true;
    }

    const bool show_clock = !want_clock.empty();
    const bool show_speed = !want_speed.empty();
    const bool show_ping  = !want_ping.empty();
    const bool show_fps   = !want_fps.empty();
    const bool show_kills = !want_kills.empty();
    const bool show_telem = show_clock || show_speed || show_ping || show_fps || show_kills;

    const bool show_telem_eff = w_vis_telem && show_telem;
    if (show_telem_eff != hd.last_telem_vis) {
        hd.last_telem_vis = show_telem_eff;
        set_hidden(hd.telem_row, !show_telem_eff);
        impl_->dirty_layout = true;
    }
    if (show_clock != hd.last_telem_clock_vis) {
        hd.last_telem_clock_vis = show_clock;
        set_hidden(hd.telem_clock, !show_clock);
        impl_->dirty_layout = true;
    }
    if (show_speed != hd.last_telem_speed_vis) {
        hd.last_telem_speed_vis = show_speed;
        set_hidden(hd.telem_speed, !show_speed);
        impl_->dirty_layout = true;
    }
    if (show_ping != hd.last_telem_ping_vis) {
        hd.last_telem_ping_vis = show_ping;
        set_hidden(hd.telem_ping, !show_ping);
        impl_->dirty_layout = true;
    }
    if (show_ping && hd.telem_ping && hd.last_telem_ping_cls != ping_tone) {
        hd.last_telem_ping_cls = ping_tone;
        hd.telem_ping->SetAttribute("class", ping_tone);
        impl_->dirty_layout = true;
    }
    if (show_fps != hd.last_telem_fps_vis) {
        hd.last_telem_fps_vis = show_fps;
        set_hidden(hd.telem_fps, !show_fps);
        impl_->dirty_layout = true;
    }
    if (hd.last_telem_kills != want_kills) {
        hd.last_telem_kills = want_kills;
        set_plain_text(hd.telem_kills, want_kills);
        set_hidden(hd.telem_kills, want_kills.empty());
        impl_->dirty_layout = true;
    }

    const std::string want_extra_tr = (w_vis_extras && hd.show_extras && !is_minimal) ? hud.top_right_extra : std::string();
    if (hd.last_extra_tr != want_extra_tr) {
        hd.last_extra_tr = want_extra_tr;
        set_plain_text(hd.extra_tr, want_extra_tr);
        set_hidden(hd.extra_tr, want_extra_tr.empty());
        impl_->dirty_layout = true;
    }

    const std::string want_np = is_competitive ? std::string() : hud.now_playing;
    if (hd.last_np_text != want_np) {
        hd.last_np_text = want_np;
        set_plain_text(hd.now_playing, want_np);
        impl_->dirty_layout = true;
    }
    const bool show_np = !want_np.empty();
    if (show_np != hd.last_np_vis) {
        hd.last_np_vis = show_np;
        set_hidden(hd.now_playing, !show_np);
        impl_->dirty_layout = true;
    }

    /* 4. Centerprint */
    const bool show_cp = w_vis_cp && !hud.centerprint_text.empty() && hud.centerprint_alpha > 0.01f;
    if (show_cp != hd.last_cp_vis) {
        hd.last_cp_vis = show_cp;
        set_hidden(hd.cp_wrap, !show_cp);
        impl_->dirty_layout = true;
    }
    if (show_cp) {
        if (hd.last_cp_text != hud.centerprint_text) {
            hd.last_cp_text = hud.centerprint_text;
            set_plain_text(hd.cp_text, hud.centerprint_text);
            impl_->dirty_layout = true;
        }
        int cp_q = std::clamp(static_cast<int>(std::lround(hud.centerprint_alpha * 100.0f)), 0, 100);
        if (cp_q != hd.last_cp_alpha_q) {
            hd.last_cp_alpha_q = cp_q;
            if (hd.cp_wrap) {
                char obuf[16];
                std::snprintf(obuf, sizeof(obuf), "%.2f", static_cast<float>(cp_q) * 0.01f);
                hd.cp_wrap->SetProperty("opacity", obuf);
            }
            impl_->dirty_layout = true;
        }
    }

    /* 5. Subtitles (auto-lifted above horizontal weapon bar if present) */
    static const std::string kEmptyStr;
    const std::string &sub0 = !hud.subtitle_lines.empty() ? hud.subtitle_lines[0] : hud.subtitle_line;
    const std::string &sub1 = hud.subtitle_lines.size() > 1 ? hud.subtitle_lines[1] : kEmptyStr;
    const std::string &sub2 = hud.subtitle_lines.size() > 2 ? hud.subtitle_lines[2] : kEmptyStr;
    const std::string &sub3 = hud.subtitle_lines.size() > 3 ? hud.subtitle_lines[3] : kEmptyStr;
    const std::string *subs[4] = { &sub0, &sub1, &sub2, &sub3 };
    bool any_sub = false;
    for (int i = 0; i < 4; ++i) {
        bool vis = !subs[i]->empty();
        if (vis) any_sub = true;
        if (hd.last_sub_text[i] != *subs[i]) {
            hd.last_sub_text[i] = *subs[i];
            set_plain_text(hd.sub_line[i], *subs[i]);
            impl_->dirty_layout = true;
        }
        if (vis != hd.last_sub_line_vis[i]) {
            hd.last_sub_line_vis[i] = vis;
            set_hidden(hd.sub_line[i], !vis);
            impl_->dirty_layout = true;
        }
    }
    const bool any_sub_allowed = any_sub && w_vis_subs;
    if (any_sub_allowed != hd.last_sub_vis) {
        hd.last_sub_vis = any_sub_allowed;
        set_hidden(hd.subtitles, !any_sub_allowed);
        impl_->dirty_layout = true;
    }
    const int wb_total_dp = (hud.weapon_bar_bottom_px > 0)
        ? (static_cast<int>(std::lround(hud.weapon_bar_bottom_px / dpr)) + 6)
        : 0;
    const bool vitals_at_bc = (plan.At(HudWidgetId::Vitals).zone == HudZone::BottomCenter) ||
                              (plan.At(HudWidgetId::Ammo).zone == HudZone::BottomCenter);
    const int vitals_est_dp = hud.hide_vitals ? 0
                            : (hud.party_count > 0 ? 74
                            : (hd.compact ? 46
                            : (is_minimal ? 52 : static_cast<int>(std::lround(66.0f * hd.scale)))));
    const int wb_lift_dp = (is_competitive && wb_total_dp > 0)
        ? 0
        : (vitals_at_bc ? std::max(0, wb_total_dp - vitals_est_dp) : wb_total_dp);
    const int lift_key = (vitals_at_bc ? 10000 : 0) + wb_lift_dp;
    if (lift_key != hd.last_sub_mb_dp) {
        hd.last_sub_mb_dp = lift_key;
        if (vitals_at_bc) {
            if (hd.wb_spacer) {
                hd.wb_spacer->SetProperty("height", "0dp");
                set_hidden(hd.wb_spacer, true);
            }
            if (hd.vitals_pair) {
                if (wb_lift_dp > 0) {
                    char mbuf[32];
                    std::snprintf(mbuf, sizeof(mbuf), "%ddp", wb_lift_dp);
                    hd.vitals_pair->SetProperty("margin-top", mbuf);
                } else {
                    hd.vitals_pair->RemoveProperty("margin-top");
                }
            }
        } else {
            if (hd.vitals_pair)
                hd.vitals_pair->RemoveProperty("margin-top");
            if (hd.wb_spacer) {
                if (wb_lift_dp > 0) {
                    char hbuf[32];
                    std::snprintf(hbuf, sizeof(hbuf), "%ddp", wb_lift_dp);
                    hd.wb_spacer->SetProperty("height", hbuf);
                    set_hidden(hd.wb_spacer, false);
                } else {
                    hd.wb_spacer->SetProperty("height", "0dp");
                    set_hidden(hd.wb_spacer, true);
                }
            }
        }
        impl_->dirty_layout = true;
    }

    /* 5b. Retained Chat & Notification Feed + Inline Chat Input */
    {
        Rml::Element *chat_el = hd.widget[static_cast<size_t>(HudWidgetId::Chat)];
        const bool show_chat = w_vis_chat && hud.hud_owns_chat &&
                               (hud.chat_line_count > 0 || hud.chat_input_open || hud.chat_scroll > 0);
        if (show_chat != hd.last_chat_vis) {
            hd.last_chat_vis = show_chat;
            set_hidden(chat_el, !show_chat);
            impl_->dirty_layout = true;
        }
        if (show_chat && chat_el) {
            std::string ccls = "hud-widget hud-w-chat";
            if (hud.chat_width_mode == 0)      ccls += " hud-chat-w-compact";
            else if (hud.chat_width_mode >= 2) ccls += " hud-chat-w-wide";
            else                               ccls += " hud-chat-w-std";
            if (hud.chat_bg_mode == 1)         ccls += " hud-chat-bg-glass";
            else if (hud.chat_bg_mode == 2)    ccls += " hud-chat-bg-solid";
            else if (hud.chat_bg_mode == 3)    ccls += " hud-chat-bg-minimal";
            if (hud.chat_input_open)           ccls += " hud-chat-open";
            if (hud.chat_scroll > 0)           ccls += " hud-chat-scrolled";
            const int cpct = plan.At(HudWidgetId::Chat).scale_pct;
            if (cpct != 100) {
                char scb[24];
                std::snprintf(scb, sizeof(scb), " hud-wscale-%d", cpct);
                ccls += scb;
            }
            if (hd.last_chat_cls != ccls) {
                hd.last_chat_cls = ccls;
                chat_el->SetAttribute("class", ccls);
                impl_->dirty_layout = true;
            }

            const bool show_head = hud.chat_input_open || hud.chat_scroll > 0;
            if (show_head != hd.last_chat_head_vis) {
                hd.last_chat_head_vis = show_head;
                set_hidden(hd.chat_head, !show_head);
                set_hidden(hd.chat_scroll_track, !show_head || hud.chat_max_scroll <= 0);
                impl_->dirty_layout = true;
            }
            if (show_head) {
                char hlbl[64], hhint[64];
                if (hud.chat_scroll > 0) {
                    std::snprintf(hlbl, sizeof(hlbl), "HISTORY  -%d / %d", hud.chat_scroll, hud.chat_total);
                    std::snprintf(hhint, sizeof(hhint), "PgUp/PgDn Scroll  •  Ctrl+End Latest");
                } else {
                    std::snprintf(hlbl, sizeof(hlbl), "CHAT & FEED (%d)", hud.chat_total);
                    std::snprintf(hhint, sizeof(hhint), hud.chat_max_scroll > 0
                        ? "PgUp/Wheel Scroll  •  Esc Cancel"
                        : "Enter Send  •  Esc Cancel");
                }
                if (hd.last_chat_head_lbl != hlbl) {
                    hd.last_chat_head_lbl = hlbl;
                    set_plain_text(hd.chat_head_lbl, hlbl);
                    impl_->dirty_layout = true;
                }
                if (hd.last_chat_head_hint != hhint) {
                    hd.last_chat_head_hint = hhint;
                    set_plain_text(hd.chat_head_hint, hhint);
                    impl_->dirty_layout = true;
                }
                const int spct = (hud.chat_max_scroll > 0)
                    ? std::clamp(100 - (hud.chat_scroll * 100) / hud.chat_max_scroll, 8, 100)
                    : -1;
                if (spct != hd.last_chat_scroll_pct) {
                    hd.last_chat_scroll_pct = spct;
                    set_hidden(hd.chat_scroll_track, spct < 0);
                    if (spct >= 0 && hd.chat_scroll_fill) {
                        char wbuf[16];
                        std::snprintf(wbuf, sizeof(wbuf), "%d%%", spct);
                        hd.chat_scroll_fill->SetProperty("width", wbuf);
                    }
                    impl_->dirty_layout = true;
                }
            }

            const int n_lines = std::clamp(hud.chat_line_count, 0, kHudMaxChatLines);
            for (int i = 0; i < kHudMaxChatLines; ++i) {
                if (i < n_lines && !hud.chat_lines[i].text.empty()) {
                    const auto &ln = hud.chat_lines[i];
                    const int aq = std::clamp(static_cast<int>(std::lround(ln.alpha * 100.0f)), 5, 100);
                    const auto &timestamp = hud.chat_show_timestamps ? ln.timestamp : kEmptyStr;
                    auto &last = hd.last_chat_row[i];
                    if (last.kind != ln.kind || last.timestamp != timestamp || last.text != ln.text) {
                        last.kind = ln.kind;
                        last.timestamp = timestamp;
                        last.text = ln.text;
                        if (hd.chat_row[i]) {
                            const char *kcls = (ln.kind == 1) ? "hud-chat-row chat-kind-team"
                                             : (ln.kind == 2) ? "hud-chat-row chat-kind-notify"
                                             : (ln.kind == 3) ? "hud-chat-row chat-kind-system"
                                                              : "hud-chat-row chat-kind-msg";
                            hd.chat_row[i]->SetAttribute("class", kcls);
                        }
                        set_plain_text(hd.chat_ts[i], timestamp);
                        set_hidden(hd.chat_ts[i], timestamp.empty());

                        const bool show_tag = (ln.kind == 1);
                        set_plain_text(hd.chat_tag[i], show_tag ? std::string("TEAM") : std::string());
                        set_hidden(hd.chat_tag[i], !show_tag);

                        std::string spk, msg = ln.text;
                        if (ln.kind <= 1) {
                            size_t col = ln.text.find(": ");
                            if (col != std::string::npos && col >= 1 && col <= 28) {
                                spk = ln.text.substr(0, col + 1);
                                msg = ln.text.substr(col + 2);
                            }
                        }
                        set_plain_text(hd.chat_spk[i], spk);
                        set_hidden(hd.chat_spk[i], spk.empty());
                        set_plain_text(hd.chat_msg[i], msg);
                        set_hidden(hd.chat_row[i], false);
                        impl_->dirty_layout = true;
                    }
                    if (hd.last_chat_row_alpha_q[i] != aq) {
                        hd.last_chat_row_alpha_q[i] = aq;
                        if (hd.chat_row[i]) {
                            char ob[16];
                            std::snprintf(ob, sizeof(ob), "%.2f", static_cast<float>(aq) * 0.01f);
                            hd.chat_row[i]->SetProperty("opacity", ob);
                        }
                        impl_->dirty_layout = true;
                    }
                } else if (hd.last_chat_row_alpha_q[i] >= 0) {
                    hd.last_chat_row[i].text.clear();
                    hd.last_chat_row_alpha_q[i] = -1;
                    set_hidden(hd.chat_row[i], true);
                    impl_->dirty_layout = true;
                }
            }

            if (hud.chat_input_open != hd.last_chat_in_vis) {
                hd.last_chat_in_vis = hud.chat_input_open;
                set_hidden(hd.chat_in_wrap, !hud.chat_input_open);
                impl_->dirty_layout = true;
            }
            if (hud.chat_input_open) {
                if (hud.chat_input_team != hd.last_chat_in_team) {
                    hd.last_chat_in_team = hud.chat_input_team;
                    if (hd.chat_in_wrap) hd.chat_in_wrap->SetClass("chat-input-team", hud.chat_input_team);
                    set_plain_text(hd.chat_in_mode, hud.chat_input_team ? "TEAM" : "SAY");
                    impl_->dirty_layout = true;
                }
                const int cur = std::clamp(hud.chat_input_cursor, 0, static_cast<int>(hud.chat_input_text.size()));
                if (hd.last_chat_in_text != hud.chat_input_text || hd.last_chat_in_cursor != cur) {
                    hd.last_chat_in_text = hud.chat_input_text;
                    hd.last_chat_in_cursor = cur;
                    const bool empty = hud.chat_input_text.empty();
                    set_plain_text(hd.chat_in_pre, hud.chat_input_text.substr(0, static_cast<size_t>(cur)));
                    set_plain_text(hd.chat_in_post, hud.chat_input_text.substr(static_cast<size_t>(cur)));
                    set_hidden(hd.chat_in_ph, !empty);
                    impl_->dirty_layout = true;
                }
            }
        }
    }

    /* 6. Anachronox Dialogue & Interact Prompt */
    const bool show_dlg = !hud.dialogue_line1.empty();
    if (show_dlg != hd.last_dlg_vis) {
        hd.last_dlg_vis = show_dlg;
        set_hidden(hd.dlg_panel, !show_dlg);
        impl_->dirty_layout = true;
    }
    if (show_dlg) {
        const std::string spk = hud.dialogue_speaker.empty() ? std::string("Fatima") : hud.dialogue_speaker;
        if (hd.last_dlg_speaker != spk) {
            hd.last_dlg_speaker = spk;
            set_plain_text(hd.dlg_speaker, spk);
            impl_->dirty_layout = true;
        }
        if (hd.last_dlg_line1 != hud.dialogue_line1) {
            hd.last_dlg_line1 = hud.dialogue_line1;
            set_plain_text(hd.dlg_line1, hud.dialogue_line1);
            impl_->dirty_layout = true;
        }
        if (hd.last_dlg_line2 != hud.dialogue_line2) {
            hd.last_dlg_line2 = hud.dialogue_line2;
            set_plain_text(hd.dlg_line2, hud.dialogue_line2);
            set_hidden(hd.dlg_line2, hud.dialogue_line2.empty());
            impl_->dirty_layout = true;
        }
    }
    const std::string want_interact = show_dlg ? std::string() : hud.interact_prompt;
    if (hd.last_interact != want_interact) {
        hd.last_interact = want_interact;
        set_plain_text(hd.interact_pill, want_interact);
        set_hidden(hd.interact_pill, want_interact.empty());
        impl_->dirty_layout = true;
    }

    /* 7. Status Badges & Weapon Line */
    const bool allow_badges = w_vis_extras && hd.show_extras && !is_minimal;
    int shown_badges = 0;
    for (int i = 0; i < 6; ++i) {
        const bool valid = allow_badges && i < hud.badge_count && !hud.badges[i].text.empty();
        const std::string txt = valid ? hud.badges[i].text : std::string();
        std::string bcls = "hud-badge";
        if (valid && !hud.badges[i].tone.empty()) {
            bcls += " badge-" + hud.badges[i].tone;
        }
        if (valid) ++shown_badges;
        if (hd.last_badge_txt[i] != txt) {
            hd.last_badge_txt[i] = txt;
            set_plain_text(hd.badge[i], txt);
            set_hidden(hd.badge[i], txt.empty());
            impl_->dirty_layout = true;
        }
        if (valid && hd.badge[i] && hd.last_badge_cls[i] != bcls) {
            hd.last_badge_cls[i] = bcls;
            hd.badge[i]->SetAttribute("class", bcls);
            impl_->dirty_layout = true;
        }
    }
    const bool any_badges = shown_badges > 0;
    if (any_badges != hd.last_extras_vis) {
        hd.last_extras_vis = any_badges;
        set_hidden(hd.extras_row, !any_badges);
        impl_->dirty_layout = true;
    }

    const std::string want_wline = (w_vis_extras && hd.show_extras && !is_minimal && !is_competitive)
        ? hud.weapon_line : std::string();
    if (hd.last_weapon_line != want_wline) {
        hd.last_weapon_line = want_wline;
        set_plain_text(hd.weapon_line, want_wline);
        set_hidden(hd.weapon_line, want_wline.empty());
        impl_->dirty_layout = true;
    }

    /* 8. Anachronox 3-Member RPG Party Dock */
    const int pcount = (w_vis_vitals && !hud.hide_vitals && hud.party_count > 0) ? std::clamp(hud.party_count, 0, 3) : 0;
    if (pcount != hd.last_party_count) {
        hd.last_party_count = pcount;
        set_hidden(hd.party_dock, pcount == 0);
        for (int i = 0; i < 3; ++i) {
            set_hidden(hd.party_card[i], i >= pcount);
        }
        impl_->dirty_layout = true;
    }
    for (int i = 0; i < pcount; ++i) {
        const auto &m = hud.party[i];
        auto &last = hd.last_party[i];
        if (!hd.last_party_valid[i] || last.name != m.name || last.level != m.level ||
            last.hp != m.hp || last.max_hp != m.max_hp || last.nrg != m.nrg ||
            last.max_nrg != m.max_nrg || last.is_leader != m.is_leader) {
            last = m;
            hd.last_party_valid[i] = true;
            auto percent = [](int value, int maximum) {
                if (maximum <= 0) return 0;
                return static_cast<int>((int64_t{100} * std::clamp(value, 0, maximum)) / maximum);
            };
            const int hp_pct = percent(m.hp, m.max_hp);
            const int nr_pct = percent(m.nrg, m.max_nrg);
            if (hd.party_card[i]) {
                hd.party_card[i]->SetClass("is-leader", m.is_leader);
            }
            set_plain_text(hd.party_name[i], m.name);
            char tmp[32];
            std::snprintf(tmp, sizeof(tmp), "LV.%d", m.level);
            set_plain_text(hd.party_lvl[i], tmp);
            std::snprintf(tmp, sizeof(tmp), "%d/%d", m.hp, m.max_hp);
            set_plain_text(hd.party_hp_val[i], tmp);
            std::snprintf(tmp, sizeof(tmp), "%d/%d", m.nrg, m.max_nrg);
            set_plain_text(hd.party_nrg_val[i], tmp);
            if (hd.party_hp_fill[i]) {
                std::snprintf(tmp, sizeof(tmp), "%d%%", hp_pct);
                hd.party_hp_fill[i]->SetProperty("width", tmp);
                hd.party_hp_fill[i]->SetProperty("background-color",
                    hp_pct < 33 ? "#ef4444" : (hp_pct < 55 ? "#f59e0b" : "#34d399"));
            }
            if (hd.party_nrg_fill[i]) {
                std::snprintf(tmp, sizeof(tmp), "%d%%", nr_pct);
                hd.party_nrg_fill[i]->SetProperty("width", tmp);
            }
            impl_->dirty_layout = true;
        }
    }

    /* 9. Standard 1-5 Vitals Slots (with full backwards compatibility for legacy HudSnapshot) */
    int scount = 0;
    HudSlotView resolved[FNTECH2_UI_MAX_HUD_SLOTS];

    if (hud.slot_rich_count > 0) {
        scount = std::clamp(hud.slot_rich_count, 1, FNTECH2_UI_MAX_HUD_SLOTS);
        for (int i = 0; i < scount; ++i) {
            resolved[i] = hud.slots[i];
            if (resolved[i].value_text.empty()) {
                std::snprintf(buf, sizeof(buf), "%d", resolved[i].value_int);
                resolved[i].value_text = buf;
            }
        }
    } else if (hud.slot_count > 0) {
        scount = std::clamp(hud.slot_count, 1, FNTECH2_UI_MAX_HUD_SLOTS);
        for (int i = 0; i < scount; ++i) {
            resolved[i].label = hud.slot_labels[i];
            resolved[i].value_int = hud.slot_values[i];
            std::snprintf(buf, sizeof(buf), "%d", hud.slot_values[i]);
            resolved[i].value_text = buf;
            resolved[i].bar_frac = (i == 0) ? std::clamp(hud.slot_values[i] / 100.0f, 0.0f, 1.0f)
                                 : ((i == 1 && hud.slot_values[i] > 0) ? std::clamp(hud.slot_values[i] / 100.0f, 0.0f, 1.0f) : -1.0f);
            resolved[i].tone = (i == 0) ? (hud.slot_values[i] <= 25 ? "health-low" : "health")
                             : (i == 1 ? "armor" : (i == 2 ? "ammo" : "accent"));
        }
    } else if (impl_->ui_spec && impl_->ui_spec->hud_slot_count > 0) {
        scount = std::clamp(impl_->ui_spec->hud_slot_count, 1, FNTECH2_UI_MAX_HUD_SLOTS);
        for (int i = 0; i < scount; ++i) {
            resolved[i].label = impl_->ui_spec->hud_slot_labels[i] ? impl_->ui_spec->hud_slot_labels[i] : "";
        }
        resolved[0].value_int = hud.health;
        if (scount >= 2) resolved[1].value_int = hud.armor;
        if (scount >= 3) resolved[2].value_int = hud.ammo;
        for (int i = 0; i < scount; ++i) {
            std::snprintf(buf, sizeof(buf), "%d", resolved[i].value_int);
            resolved[i].value_text = buf;
            resolved[i].bar_frac = (i == 0) ? std::clamp(resolved[i].value_int / 100.0f, 0.0f, 1.0f)
                                 : ((i == 1 && resolved[i].value_int > 0) ? std::clamp(resolved[i].value_int / 100.0f, 0.0f, 1.0f) : -1.0f);
            resolved[i].tone = (i == 0) ? (resolved[i].value_int <= 25 ? "health-low" : "health")
                             : (i == 1 ? "armor" : (i == 2 ? "ammo" : "accent"));
        }
    } else {
        scount = 3;
        resolved[0] = { "HEALTH", std::to_string(hud.health), "", hud.health, std::clamp(hud.health / 100.0f, 0.0f, 1.0f), hud.health <= 25 ? "health-low" : "health" };
        resolved[1] = { "ARMOR",  std::to_string(hud.armor),  "", hud.armor,  hud.armor > 0 ? std::clamp(hud.armor / 100.0f, 0.0f, 1.0f) : -1.0f, "armor" };
        resolved[2] = { "AMMO",   std::to_string(hud.ammo),   "", hud.ammo,   -1.0f, "ammo" };
    }

    impl_->SetBound(impl_->hud_slot_count, scount, "hud_slot_count");

    const bool show_bottom_dock = !hud.hide_vitals && pcount == 0 && (w_vis_vitals || w_vis_ammo);

    bool any_left = false;
    bool any_right = false;
    for (int i = 0; i < FNTECH2_UI_MAX_HUD_SLOTS; ++i) {
        bool slot_present = (i < scount) && !resolved[i].label.empty();
        bool group_allowed = (i < 2) ? w_vis_vitals : w_vis_ammo;
        bool vis = show_bottom_dock && slot_present && group_allowed;
        if (vis && is_minimal && scount > 2) {
            /* In Minimal mode: keep Health (0), Armor (1) only when > 0, and primary Ammo (2); hide extras 3..4 */
            if (i >= 3) vis = false;
            else if (i == 1 && resolved[1].value_int <= 0 && resolved[1].value_text == "0") vis = false;
        } else if (vis && is_competitive && i >= 3) {
            vis = false;
        }

        if (slot_present) {
            if (hd.last_slot_lbl_txt[i] != resolved[i].label) {
                hd.last_slot_lbl_txt[i] = resolved[i].label;
                set_plain_text(hd.slot_lbl[i], resolved[i].label);
                impl_->dirty_layout = true;
            }
            if (hd.last_slot_val_txt[i] != resolved[i].value_text) {
                hd.last_slot_val_txt[i] = resolved[i].value_text;
                set_plain_text(hd.slot_val[i], resolved[i].value_text);
                impl_->dirty_layout = true;
            }
        }

        if (vis) {
            if (i < 2) any_left = true;
            else       any_right = true;
        }
        const bool visibility_changed = vis != hd.last_slot_vis[i];
        if (visibility_changed) {
            hd.last_slot_vis[i] = vis;
            set_hidden(hd.slot_card[i], !vis);
            impl_->dirty_layout = true;
        }
        if (!vis) continue;

        const auto &tone = resolved[i].tone;
        if (hd.slot_card[i] && (visibility_changed || hd.last_slot_tone[i] != tone)) {
            hd.last_slot_tone[i] = tone;
            hd.slot_card[i]->SetAttribute("class", tone.empty() ? "hud-stat" : "hud-stat hud-tone-" + tone);
            impl_->dirty_layout = true;
        }

        const std::string want_sub = (is_minimal || is_competitive) ? std::string() : resolved[i].sub_text;
        if (hd.last_slot_sub[i] != want_sub) {
            hd.last_slot_sub[i] = want_sub;
            set_plain_text(hd.slot_sub[i], want_sub);
            set_hidden(hd.slot_sub[i], want_sub.empty());
            impl_->dirty_layout = true;
        }

        int bar_pct = (hd.bars_enabled && !is_minimal && resolved[i].bar_frac >= 0.0f)
            ? std::clamp(static_cast<int>(std::lround(resolved[i].bar_frac * 100.0f)), 0, 100)
            : -1;
        if (bar_pct != hd.last_slot_bar_pct[i]) {
            hd.last_slot_bar_pct[i] = bar_pct;
            set_hidden(hd.slot_bar[i], bar_pct < 0);
            if (bar_pct >= 0 && hd.slot_fill[i]) {
                char pbuf[16];
                std::snprintf(pbuf, sizeof(pbuf), "%d%%", bar_pct);
                hd.slot_fill[i]->SetProperty("width", pbuf);
            }
            impl_->dirty_layout = true;
        }
    }

    if (any_left != hd.last_group_left_vis) {
        hd.last_group_left_vis = any_left;
        set_hidden(hd.group_left, !any_left);
        impl_->dirty_layout = true;
    }
    const bool show_vitals = any_left || pcount > 0;
    if (show_vitals != hd.last_vitals_vis) {
        hd.last_vitals_vis = show_vitals;
        set_hidden(hd.widget[static_cast<size_t>(HudWidgetId::Vitals)], !show_vitals);
        impl_->dirty_layout = true;
    }
    if (any_right != hd.last_group_right_vis) {
        hd.last_group_right_vis = any_right;
        set_hidden(hd.group_right, !any_right);
        set_hidden(hd.widget[static_cast<size_t>(HudWidgetId::Ammo)], !any_right);
        impl_->dirty_layout = true;
    }

    if (impl_->dirty_layout) {
        double t0 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
        impl_->context->Update();
        double t1 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
        impl_->stats.cpu_update_ms = (t1 - t0) * 1000.0;
        impl_->stats.layout_passes = 1;
        impl_->dirty_layout = false;
    } else {
        impl_->stats.layout_passes = 0;
        impl_->stats.cpu_update_ms = 0.0;
    }

    impl_->render_iface->BeginFrame();
    double t0 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    impl_->context->Render();
    impl_->render_iface->EndFrame();
    double t1 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    impl_->stats.cpu_render_ms = (t1 - t0) * 1000.0;
}

void RmlRuntime::OnMouseMove(int x, int y)
{
    if (!impl_->initialized || !impl_->context) return;
    if (impl_->con_osk && impl_->con_osk->OnOskMouseMove(x, y)) return;
    if (!impl_->menu_open) return;
    if (impl_->using_gamepad) {
        impl_->using_gamepad = false;
        impl_->UpdatePromptGlyphs();
    }
    impl_->context->ProcessMouseMove(x, y, 0);
    impl_->dirty_layout = true;
}

void RmlRuntime::OnMouseButton(int button, bool down)
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open) return;
    impl_->pointer_down = down;
    impl_->last_activity_sec = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    if (down) impl_->context->ProcessMouseButtonDown(button, 0);
    else impl_->context->ProcessMouseButtonUp(button, 0);
    impl_->dirty_layout = true;
}

void RmlRuntime::OnMouseWheel(float delta_y)
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open) return;
    if (delta_y != 0.0f) {
        const int step = (delta_y > 0.0f) ? 3 : -3;
        if (impl_->active_screen == "settings" && impl_->settings_tab == 8 &&
            impl_->settings_filter.empty() && impl_->keybind_rows.size() > kMaxKeyBindSlots) {
            impl_->keybind_offset += step;
            impl_->SyncKeyBindSlots();
            impl_->dirty_layout = true;
            return;
        }
        if (impl_->active_screen == "settings" &&
            (impl_->settings_tab > 0 || !impl_->settings_filter.empty())) {
            int group = !impl_->settings_filter.empty() ? 0 : impl_->settings_tab;
            if (group >= 0 && group < static_cast<int>(kSettingsTabGroups) &&
                impl_->tab_settings[group].size() > kMaxSettingSlots) {
                impl_->tab_offsets[group] += step;
                impl_->SyncSettingsGroupSlots(group);
                impl_->dirty_layout = true;
                return;
            }
        }
        if (impl_->active_screen == "campaigns" && impl_->filtered_maps.size() > kMaxVisibleRows) {
            impl_->maps_list.offset += step;
            impl_->RebuildMapsWindow();
            return;
        }
        if (impl_->active_screen == "multiplayer" && impl_->mp_tab == 0 &&
            impl_->filtered_servers.size() > kMaxVisibleRows) {
            impl_->servers_list.offset += step;
            impl_->RebuildServersWindow();
            return;
        }
        if (impl_->active_screen == "demos" && impl_->filtered_demos.size() > kMaxVisibleRows) {
            impl_->demos_list.offset += step;
            impl_->RebuildDemosWindow();
            return;
        }
    }
    impl_->context->ProcessMouseWheel(Rml::Vector2f(0.0f, delta_y), 0);
    impl_->dirty_layout = true;
}

bool RmlRuntime::OnKeyEvent(int rml_key, int modifiers, bool down, bool is_gamepad)
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open) return false;
    if (impl_->using_gamepad != is_gamepad) {
        impl_->using_gamepad = is_gamepad;
        impl_->UpdatePromptGlyphs();
    }
    impl_->last_activity_sec = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    impl_->dirty_layout = true;

    if (down && impl_->cap_career && impl_->quit_modal_open &&
        (rml_key == Rml::Input::KI_Y || rml_key == Rml::Input::KI_N)) {
        impl_->HandleAction(rml_key == Rml::Input::KI_Y ? "confirm_quit" : "cancel_quit");
        return true;
    }
    if (down && rml_key == Rml::Input::KI_ESCAPE) {
        if (impl_->con_osk && impl_->con_osk->IsOskActive() && !impl_->con_osk->IsOskServingConsole()) {
            impl_->con_osk->ExecOskCommand("cancel", 0);
            impl_->dirty_layout = true;
            return true;
        }
        /* Smart Esc: if the active screen has a search filter applied, clear it first
         * (with back SFX) instead of exiting the screen; second Esc navigates back. */
        Rml::Element *foc = impl_->context->GetFocusElement();
        if (impl_->active_screen == "settings" && !impl_->settings_filter.empty()) {
            if (foc && foc->GetTagName() == "input") foc->Blur();
            impl_->HandleAction("clear_settings_filter");
            return true;
        }
        if (impl_->active_screen == "campaigns" && !impl_->maps_filter.empty()) {
            if (foc && foc->GetTagName() == "input") foc->Blur();
            impl_->HandleAction("clear_maps_filter");
            return true;
        }
        if (impl_->active_screen == "multiplayer" && impl_->mp_tab == 0 && !impl_->servers_filter.empty()) {
            if (foc && foc->GetTagName() == "input") foc->Blur();
            impl_->HandleAction("clear_servers_filter");
            return true;
        }
        if (impl_->active_screen == "demos" && !impl_->demos_filter.empty()) {
            if (foc && foc->GetTagName() == "input") foc->Blur();
            impl_->HandleAction("clear_demos_filter");
            return true;
        }
        impl_->HandleAction("back");
        return true;
    }

    /* Instant keyboard search jump: Ctrl+F or '/' focuses the active screen's search box */
    if (down) {
        Rml::Element *foc = impl_->context->GetFocusElement();
        const bool in_text_input = (foc && foc->GetTagName() == "input");
        const bool ctrl_f = ((modifiers & Rml::Input::KM_CTRL) != 0) && (rml_key == Rml::Input::KI_F);
        const bool slash_jump = (!in_text_input && rml_key == Rml::Input::KI_OEM_2 &&
                                 (modifiers & (Rml::Input::KM_CTRL | Rml::Input::KM_ALT | Rml::Input::KM_SHIFT)) == 0);
        if (ctrl_f || slash_jump) {
            auto sh_it = impl_->shell_slots.find(impl_->active_screen);
            if (sh_it != impl_->shell_slots.end() && sh_it->second.search_input &&
                (impl_->active_screen != "multiplayer" || impl_->mp_tab == 0)) {
                sh_it->second.search_input->Focus();
                impl_->suppress_next_slash_char = slash_jump;
                if (impl_->ui_spec) impl_->PlayMenuSound(impl_->ui_spec->menu_sound_move);
                return true;
            }
        } else {
            impl_->suppress_next_slash_char = false;
        }
    }

    if (down && impl_->active_screen == "settings") {
        Rml::Element *foc = impl_->context->GetFocusElement();
        bool in_text_input = (foc && foc->GetTagName() == "input");
        if (!in_text_input) {
            static const int kTabOrder[kSettingsTotalTabs] = { 0, 1, 2, 3, 4, 8, 5, 6, 7 };
            if (rml_key >= Rml::Input::KI_1 && rml_key <= Rml::Input::KI_9) {
                impl_->SelectSettingsTab(kTabOrder[rml_key - Rml::Input::KI_1]);
                return true;
            }
            if (rml_key == Rml::Input::KI_PRIOR || rml_key == Rml::Input::KI_NEXT) {
                int cur_pos = 0;
                for (int i = 0; i < static_cast<int>(kSettingsTotalTabs); ++i) {
                    if (kTabOrder[i] == impl_->settings_tab) { cur_pos = i; break; }
                }
                int delta = (rml_key == Rml::Input::KI_NEXT) ? 1 : -1;
                int next_pos = (cur_pos + delta + static_cast<int>(kSettingsTotalTabs)) % static_cast<int>(kSettingsTotalTabs);
                impl_->SelectSettingsTab(kTabOrder[next_pos]);
                return true;
            }
        }
    }

    if (down && (rml_key == Rml::Input::KI_RETURN || rml_key == Rml::Input::KI_NUMPADENTER)) {
        if (Rml::Element *foc = impl_->context->GetFocusElement()) {
            if (foc->GetTagName() != "input") {
                foc->Click();
                return true;
            }
        }
    }

    auto ki = static_cast<Rml::Input::KeyIdentifier>(rml_key);
    if (down) impl_->context->ProcessKeyDown(ki, modifiers);
    else impl_->context->ProcessKeyUp(ki, modifiers);
    return true;
}

void RmlRuntime::OnCharEvent(uint32_t codepoint)
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open) return;
    if (impl_->bind_capture_active) return;
    if (impl_->suppress_next_slash_char) {
        impl_->suppress_next_slash_char = false;
        if (codepoint == '/') return;
    }
    if (codepoint < 32) return;
    impl_->context->ProcessTextInput(static_cast<Rml::Character>(codepoint));
    impl_->dirty_layout = true;
}

bool RmlRuntime::IsKeyBindCapturing() const
{
    return impl_->initialized && impl_->menu_open && impl_->bind_capture_active;
}

bool RmlRuntime::OnKeyBindCapture(int engine_key, bool down)
{
    if (!impl_->initialized || !impl_->menu_open || !impl_->bind_capture_active)
        return false;
    if (!down)
        return true; /* Consume release of button that triggered capture */

    impl_->last_activity_sec = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;

    /* Escape (27) or Pad Start (306) cancels capture cleanly */
    if (engine_key == 27 || engine_key == 306) {
        impl_->SetBound(impl_->bind_capture_active, false, "bind_capture_active");
        impl_->SetBound(impl_->status_notice, std::string("Key bind cancelled."), "status_notice");
        if (impl_->ui_spec) impl_->PlayMenuSound(impl_->ui_spec->menu_sound_back);
        impl_->SyncKeyBindSlots();
        impl_->dirty_layout = true;
        return true;
    }

    /* Backspace (8) or Delete (127) clears all bindings for this command */
    if (engine_key == 8 || engine_key == 127) {
        if (impl_->host.unbind_cmd && !impl_->bind_capture_cmd.empty()) {
            impl_->host.unbind_cmd(impl_->bind_capture_cmd);
        }
        impl_->SetBound(impl_->bind_capture_active, false, "bind_capture_active");
        impl_->SetBound(impl_->status_notice, "Cleared bindings for " + impl_->bind_capture_label + ".", "status_notice");
        if (impl_->ui_spec) impl_->PlayMenuSound(impl_->ui_spec->menu_sound_back);
        impl_->RebuildKeyBinds();
        impl_->dirty_layout = true;
        return true;
    }

    if (engine_key > 0 && impl_->host.bind_key_num && !impl_->bind_capture_cmd.empty()) {
        std::string prev_cmd = impl_->host.get_key_binding_cmd ? impl_->host.get_key_binding_cmd(engine_key) : std::string();
        std::string prev_label;
        if (!prev_cmd.empty() && !EqualsIcase(prev_cmd, impl_->bind_capture_cmd)) {
            prev_label = prev_cmd;
            for (const auto &def : GetKeyBindDefs(impl_->ui_spec ? impl_->ui_spec->caps : FNTECH2_UICAP_NONE)) {
                if (EqualsIcase(prev_cmd, def.cmd)) {
                    prev_label = def.label;
                    break;
                }
            }
        }
        impl_->host.bind_key_num(engine_key, impl_->bind_capture_cmd);
        std::string kname = impl_->host.keynum_to_name ? impl_->host.keynum_to_name(engine_key) : std::to_string(engine_key);
        std::string msg = "Bound " + impl_->bind_capture_label + " to " + kname;
        if (!prev_label.empty()) {
            msg += " (reassigned from " + prev_label + ")";
        }
        msg += ".";
        impl_->SetBound(impl_->status_notice, msg, "status_notice");
        if (impl_->ui_spec) impl_->PlayMenuSound(impl_->ui_spec->menu_sound_select);
    }
    impl_->SetBound(impl_->bind_capture_active, false, "bind_capture_active");
    impl_->RebuildKeyBinds();
    impl_->dirty_layout = true;
    return true;
}

void RmlRuntime::ClearServers()
{
    impl_->all_servers.clear();
    impl_->server_index_by_addr.clear();
    impl_->filtered_servers.clear();
    impl_->servers_filter_dirty = true;
    impl_->servers_window_pending = false;
    impl_->last_servers_rebuild_sec = -10.0;
    impl_->servers_list.offset = 0;
    if (impl_->active_screen == "multiplayer") impl_->RebuildServersWindow();
}

void RmlRuntime::AddOrUpdateServer(const ServerItem &item)
{
    auto it = impl_->server_index_by_addr.find(item.address);
    if (it != impl_->server_index_by_addr.end()) {
        impl_->all_servers[it->second] = item;
    } else {
        impl_->server_index_by_addr.emplace(item.address, impl_->all_servers.size());
        impl_->all_servers.push_back(item);
    }
    impl_->servers_filter_dirty = true;
    impl_->servers_window_pending = true;
}

void RmlRuntime::SetMapsForTest(std::vector<MapItem> maps)
{
    impl_->all_maps = std::move(maps);
    impl_->maps_filter_dirty = true;
    impl_->maps_list.offset = 0;
    if (impl_->active_screen == "campaigns") impl_->RebuildMapsWindow();
}

void RmlRuntime::SetDemosForTest(std::vector<DemoItem> demos)
{
    impl_->all_demos = std::move(demos);
    impl_->demos_filter_dirty = true;
    impl_->demos_list.offset = 0;
    if (impl_->active_screen == "demos") impl_->RebuildDemosWindow();
}

void RmlRuntime::SetSettingsFilter(const std::string &filter)
{
    impl_->SetBound(impl_->settings_filter, filter, "settings_filter");
    impl_->RebuildSettingsRows();
}

void RmlRuntime::SetSettingsTab(int tab)
{
    int clamped = std::clamp(tab, 0, static_cast<int>(kSettingsTotalTabs) - 1);
    if (impl_->settings_tab == clamped && impl_->settings_filter.empty())
        return;
    impl_->SelectSettingsTab(clamped);
}

void RmlRuntime::SetMultiplayerTab(int tab)
{
    if (!impl_->initialized) return;
    const int max_t = (impl_->cap_online_services && impl_->online_any_loaded) ? 3 : 2;
    int t = std::clamp(tab, 0, max_t);
    impl_->SetBound(impl_->mp_tab, t, "mp_tab");
    if (t == 2) impl_->RefreshFavorites();
    if (t == 3 && impl_->cap_online_services && impl_->online_any_loaded) impl_->RefreshOnlineState(true);
    impl_->dirty_layout = true;
}

void RmlRuntime::SetModsTab(int tab)
{
    if (!impl_->initialized) return;
    const int max_t = (impl_->cap_online_services && impl_->online_has_addons) ? 1 : 0;
    int t = std::clamp(tab, 0, max_t);
    impl_->SetBound(impl_->mods_tab, t, "mods_tab");
    if (t == 1 && impl_->cap_online_services) impl_->RefreshOnlineState(true);
    impl_->dirty_layout = true;
}

void RmlRuntime::SetSettingsSubcatForTest(int tab, const std::string &subcat)
{
    if (!impl_->initialized || tab < 1 || tab > 5) return;
    char vname[16];
    std::snprintf(vname, sizeof(vname), "subcat_%d", tab);
    impl_->SetBound(impl_->tab_subcats[tab], subcat, vname);
    impl_->tab_offsets[tab] = 0;
    impl_->RebuildSettingsGroup(tab, true);
    impl_->dirty_layout = true;
}

void RmlRuntime::StartKeyBindCaptureForTest(const std::string &cmd, const std::string &label)
{
    if (!impl_->initialized) return;
    impl_->bind_capture_cmd = cmd;
    impl_->SetBound(impl_->bind_capture_label, label, "bind_capture_label");
    impl_->SetBound(impl_->bind_capture_active, true, "bind_capture_active");
    impl_->SyncKeyBindSlots();
    impl_->dirty_layout = true;
}

std::string RmlRuntime::KeyBindPrimaryForTest(const std::string &cmd) const
{
    if (!impl_->initialized || !impl_->host.get_key_bindings) return {};
    std::string p, s;
    impl_->host.get_key_bindings(cmd, p, s);
    return p;
}

void RmlRuntime::ScrollList(const std::string &which, int delta)
{
    if (which == "maps") { impl_->maps_list.offset += delta; impl_->RebuildMapsWindow(); }
    else if (which == "servers") {
        impl_->servers_list.offset += delta;
        impl_->servers_window_pending = false;
        impl_->RebuildServersWindow();
    }
    else if (which == "demos") { impl_->demos_list.offset += delta; impl_->RebuildDemosWindow(); }
    else if (which == "settings") {
        int group = !impl_->settings_filter.empty() ? 0 : impl_->settings_tab;
        if (group >= 0 && group < static_cast<int>(kSettingsTabGroups)) {
            impl_->tab_offsets[group] += delta;
            impl_->SyncSettingsGroupSlots(group);
            impl_->dirty_layout = true;
        }
    }
}

void RmlRuntime::MarkDirty() { impl_->dirty_layout = true; }

void RmlRuntime::RefreshDisplays()
{
    if (!impl_->initialized) return;
    impl_->RefreshDisplayList();
    if (impl_->active_screen == "settings") {
        impl_->RebuildSettingsGroup(1, true);
        if (!impl_->settings_filter.empty()) {
            impl_->RebuildSettingsGroup(0, true);
        }
        impl_->dirty_layout = true;
    } else {
        impl_->tab_populated[1] = false;
    }
}

void RmlRuntime::StepSettingForTest(const std::string &key, int dir)
{
    if (!impl_->initialized) return;
    impl_->StepSetting(key, dir);
}

void RmlRuntime::TriggerActionForTest(const std::string &action)
{
    if (!impl_->initialized) return;
    impl_->HandleAction(action);
}

void RmlRuntime::StepPlayerForTest(const std::string &field, int dir)
{
    if (!impl_->initialized) return;
    impl_->StepPlayer(field, dir);
}

void RmlRuntime::HudEditorSelectWidgetForTest(const std::string &widget_key)
{
    if (!impl_->initialized) return;
    HudWidgetId wid = HudWidgetId::Vitals;
    if (ParseHudWidgetId(widget_key, wid)) impl_->HudEditorSelectWidget(wid);
}

void RmlRuntime::HudEditorSnapZoneForTest(const std::string &zone_key)
{
    if (!impl_->initialized) return;
    HudZone z = HudZone::BottomLeft;
    if (ParseHudZone(zone_key, z)) impl_->HudEditorMoveSelectedToZone(z);
}

void RmlRuntime::HudEditorToggleVisForTest()
{
    if (!impl_->initialized) return;
    impl_->HudEditorToggleSelectedVis();
}

void RmlRuntime::HudEditorStepScaleForTest(int dir)
{
    if (!impl_->initialized) return;
    impl_->HudEditorStepSelectedScale(dir);
}

void RmlRuntime::HudEditorApplyPresetForTest(const std::string &preset_id)
{
    if (!impl_->initialized) return;
    impl_->HudEditorApplyPreset(preset_id);
}

void RmlRuntime::HudEditorStepGlobalForTest(const std::string &prop, int dir)
{
    if (!impl_->initialized) return;
    impl_->HudEditorStepGlobal(prop, dir);
}

void RmlRuntime::HudEditorRevertForTest()
{
    if (!impl_->initialized) return;
    impl_->HudEditorRevertDraft();
}

void RmlRuntime::HudEditorResetAllForTest()
{
    if (!impl_->initialized) return;
    impl_->HudEditorResetAll();
}

void RmlRuntime::ApplyDisplayTxForTest()
{
    if (!impl_->initialized) return;
    impl_->HandleAction("tx_apply");
}

void RmlRuntime::RevertDisplayTxForTest()
{
    if (!impl_->initialized) return;
    impl_->HandleAction("tx_revert");
}

std::vector<SettingRowView> RmlRuntime::SettingsRowsForTabForTest(int tab) const
{
    if (!impl_->initialized || tab < 0 || tab >= static_cast<int>(kSettingsTabGroups))
        return {};
    if (tab >= 1 && tab <= 6 && !impl_->tab_populated[tab]) {
        impl_->RebuildSettingsGroup(tab, true);
    }
    const auto &rows = impl_->tab_settings[tab];
    return { rows.begin(), rows.end() };
}

std::string RmlRuntime::ActiveThemeFamilyForTest() const
{
    return impl_->active_theme.family_key;
}

std::string RmlRuntime::ActiveThemeTextureKeyForTest() const
{
    return impl_->active_theme.texture_key;
}

std::string RmlRuntime::ActiveThemeRcssForTest() const
{
    return impl_->file_iface ? impl_->file_iface->ActiveThemeRcss() : std::string();
}

bool RmlRuntime::OnlineAnyLoadedForTest() const { return impl_->online_any_loaded; }
bool RmlRuntime::OnlineInLobbyForTest() const { return impl_->online_in_lobby; }
std::string RmlRuntime::OnlineRoomCodeForTest() const { return impl_->online_room_code; }
int RmlRuntime::OnlineLobbiesCountForTest() const { return impl_->online_lobbies_count; }
int RmlRuntime::OnlineFriendsCountForTest() const { return impl_->online_friends_count; }
int RmlRuntime::OnlineAddonsCountForTest() const { return impl_->online_addons_count; }
void RmlRuntime::SetOnlineJoinCodeForTest(const std::string &code)
{
    impl_->SetBound(impl_->online_join_code_input, code, "online_join_code_input");
}
void RmlRuntime::SetOnlineChatInputForTest(const std::string &msg)
{
    impl_->SetBound(impl_->online_chat_input, msg, "online_chat_input");
}
void RmlRuntime::StepHostForTest(const std::string &field, int dir)
{
    if (!impl_->initialized) return;
    impl_->StepHostField(field, dir);
}

bool RmlRuntime::HasCapForTest(uint64_t cap_bit) const
{
    return impl_->ui_spec && ((impl_->ui_spec->caps & cap_bit) == cap_bit);
}

int RmlRuntime::HudSlotCountForTest() const
{
    return impl_->hud_slot_count;
}

std::string RmlRuntime::HudSlotLabelForTest(int idx) const
{
    if (idx < 0 || idx >= FNTECH2_UI_MAX_HUD_SLOTS) return {};
    return impl_->hud_dom.last_slot_lbl_txt[idx];
}

std::string RmlRuntime::HudSlotValueForTest(int idx) const
{
    if (idx < 0 || idx >= FNTECH2_UI_MAX_HUD_SLOTS) return {};
    return impl_->hud_dom.last_slot_val_txt[idx];
}

const PerfStats &RmlRuntime::Stats() const { return impl_->stats; }

std::string RmlRuntime::FormatPerfJson() const
{
    const auto &s = impl_->stats;
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "FNTECH2_UI_PERF_JSON {\"screen\":\"%s\",\"width\":%d,\"height\":%d,"
                  "\"cpu_update_ms\":%.4f,\"cpu_render_ms\":%.4f,\"page_open_ms\":%.3f,"
                  "\"layout_passes\":%u,\"geometry_compiles\":%u,\"raw_draws\":%u,"
                  "\"coalesced_draws\":%u,\"vertices\":%u,\"textures\":%u,\"prefetched\":%u}",
                  impl_->active_screen.c_str(), impl_->width, impl_->height,
                  s.cpu_update_ms, s.cpu_render_ms, s.last_page_open_ms,
                  s.layout_passes, s.geometry_compiles, s.raw_draw_calls,
                  s.coalesced_draw_calls, s.vertices, s.active_textures,
                  s.prefetched_screens);
    return std::string(buf);
}

bool RmlRuntime::ScreenHasFallback(const std::string &screen) const
{
    return impl_->fallback_screens.count(screen) > 0;
}

bool RmlRuntime::WantsTextInput() const
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open)
        return false;
    Rml::Element *foc = impl_->context->GetFocusElement();
    return foc && foc->GetTagName() == "input";
}

void RmlRuntime::SyncFromCvars()
{
    if (!impl_->initialized) return;
    impl_->hud_pref_poll_frames = 16;
    if (impl_->menu_open && !impl_->active_screen.empty()) {
        impl_->RefreshScreenData(impl_->active_screen);
    } else {
        impl_->RefreshCoreState();
    }
    if (impl_->con_osk) impl_->con_osk->SyncFromCvars();
    impl_->dirty_layout = true;
}

bool RmlRuntime::IsPlayerPreviewActive() const
{
    return impl_->menu_open && impl_->active_screen == "player" && impl_->cap_player_model_3d;
}

RectPx RmlRuntime::PlayerPreviewRectPx() const
{
    if (impl_->initialized && impl_->menu_open && impl_->active_screen == "player" && impl_->cap_player_model_3d) {
        auto sh_it = impl_->shell_slots.find("player");
        Rml::Element *el = (sh_it != impl_->shell_slots.end()) ? sh_it->second.preview_viewport : nullptr;
        if (el) {
            Rml::Vector2f off = el->GetAbsoluteOffset(Rml::BoxArea::Content);
            Rml::Vector2f sz = el->GetBox().GetSize(Rml::BoxArea::Content);
            if (sz.x > 32.0f && sz.y > 64.0f) {
                int pad = 8;
                int bottom_caption = 34;
                RectPx r;
                r.left = std::clamp(static_cast<int>(off.x) + pad, 0, impl_->width);
                r.top = std::clamp(static_cast<int>(off.y) + pad, 0, impl_->height);
                r.right = std::clamp(static_cast<int>(off.x + sz.x) - pad, r.left, impl_->width);
                r.bottom = std::clamp(static_cast<int>(off.y + sz.y) - bottom_caption, r.top, impl_->height);
                return r;
            }
        }
    }
    RectPx r;
    r.left = static_cast<int>(impl_->width * 0.56f);
    r.top = static_cast<int>(impl_->height * 0.16f);
    r.right = static_cast<int>(impl_->width * 0.94f);
    r.bottom = static_cast<int>(impl_->height * 0.84f);
    return r;
}

std::string RmlRuntime::SelectedPlayerModel() const { return impl_->player_model; }
std::string RmlRuntime::SelectedPlayerSkin() const { return impl_->player_skin; }

bool RmlRuntime::RenderConsole()
{
    return (impl_->initialized && impl_->con_osk) ? impl_->con_osk->RenderConsole() : false;
}

bool RmlRuntime::IsConsoleActive() const
{
    return impl_->initialized && impl_->con_osk && impl_->con_osk->IsConsoleActive();
}

void RmlRuntime::OnConsoleOpenStateChanged(bool open)
{
    if (impl_->initialized && impl_->con_osk) impl_->con_osk->OnConsoleOpenStateChanged(open);
}

bool RmlRuntime::OnConsoleKeyEvent(int rml_key, int modifiers, bool down, GamepadButton pad_btn)
{
    return (impl_->initialized && impl_->con_osk) ? impl_->con_osk->OnConsoleKeyEvent(rml_key, modifiers, down, pad_btn) : false;
}

bool RmlRuntime::OnConsoleMouseButton(int button, bool down)
{
    return (impl_->initialized && impl_->con_osk) ? impl_->con_osk->OnConsoleMouseButton(button, down) : false;
}

bool RmlRuntime::OnConsoleMouseWheel(float delta_y)
{
    return (impl_->initialized && impl_->con_osk) ? impl_->con_osk->OnConsoleMouseWheel(delta_y) : false;
}

void RmlRuntime::OnConsoleCharEvent(uint32_t codepoint)
{
    if (impl_->initialized && impl_->con_osk) impl_->con_osk->OnConsoleCharEvent(codepoint);
}

void RmlRuntime::OnConsoleMouseMove(int x, int y)
{
    if (impl_->initialized && impl_->con_osk) impl_->con_osk->OnConsoleMouseMove(x, y);
}

void RmlRuntime::OnConsoleMouseLeave()
{
    if (impl_->initialized && impl_->con_osk) impl_->con_osk->OnConsoleMouseLeave();
}

bool RmlRuntime::OnConsoleEscape()
{
    return (impl_->initialized && impl_->con_osk) ? impl_->con_osk->OnConsoleEscape() : false;
}

void RmlRuntime::ConsolePointerTest(int x, int y, bool has_drag, int end_x, int end_y)
{
    if (impl_->initialized && impl_->con_osk) impl_->con_osk->ConsolePointerTest(x, y, has_drag, end_x, end_y);
}

std::string RmlRuntime::FormatConsoleReport() const
{
    return (impl_->initialized && impl_->con_osk) ? impl_->con_osk->FormatConsoleReport() : "Retained console: not initialized";
}

void RmlRuntime::RenderOsk()
{
    if (impl_->initialized && impl_->con_osk) impl_->con_osk->RenderOsk(impl_->menu_open);
}

bool RmlRuntime::RenderPointer(bool in_window)
{
    return impl_->initialized && impl_->con_osk &&
           impl_->con_osk->RenderPointer(impl_->menu_open, in_window, impl_->active_theme);
}

bool RmlRuntime::IsOskActive() const
{
    return impl_->initialized && impl_->con_osk && impl_->con_osk->IsOskActive();
}

bool RmlRuntime::IsOskServingConsole() const
{
    return impl_->initialized && impl_->con_osk && impl_->con_osk->IsOskServingConsole();
}

bool RmlRuntime::OnOskGamepadKey(GamepadButton pad_btn, bool down)
{
    if (!impl_->initialized || !impl_->con_osk) return false;
    bool handled = impl_->con_osk->OnOskGamepadKey(pad_btn, down);
    if (handled) impl_->dirty_layout = true;
    return handled;
}

bool RmlRuntime::OnOskMouseButton(int button, bool down)
{
    if (!impl_->initialized || !impl_->con_osk) return false;
    bool handled = impl_->con_osk->OnOskMouseButton(button, down);
    if (handled) impl_->dirty_layout = true;
    return handled;
}

bool RmlRuntime::OnOskMouseWheel(float delta_y)
{
    if (!impl_->initialized || !impl_->con_osk) return false;
    bool handled = impl_->con_osk->OnOskMouseWheel(delta_y);
    if (handled) impl_->dirty_layout = true;
    return handled;
}

bool RmlRuntime::IsPointerOverOsk() const
{
    return impl_->initialized && impl_->con_osk && impl_->con_osk->IsPointerOverOsk();
}

std::string RmlRuntime::ExecOskCommand(const std::string &verb, int arg_index)
{
    if (!impl_->initialized || !impl_->con_osk) return "OSK: not initialized";
    std::string res = impl_->con_osk->ExecOskCommand(verb, arg_index);
    impl_->dirty_layout = true;
    return res;
}

uint32_t RmlRuntime::ConsoleLayoutPasses() const
{
    return (impl_->initialized && impl_->con_osk) ? impl_->con_osk->ConsoleLayoutPasses() : 0u;
}

uint32_t RmlRuntime::OskLayoutPasses() const
{
    return (impl_->initialized && impl_->con_osk) ? impl_->con_osk->OskLayoutPasses() : 0u;
}

bool RmlRuntime::HasGameLogoForTest() const
{
    return impl_->has_game_logo;
}

std::string RmlRuntime::LogoWidthDpForTest() const
{
    return impl_->logo_w_dp;
}

std::string RmlRuntime::LogoHeightDpForTest() const
{
    return impl_->logo_h_dp;
}

bool RmlRuntime::HasPendingAnimationForTest() const
{
    return (impl_->initialized && impl_->context) ? (impl_->context->GetNextUpdateDelay() <= 0.0) : false;
}

std::string RmlRuntime::PauseSessionLabelForTest() const { return impl_->pause_session_label; }
std::string RmlRuntime::StatusNoticeForTest() const { return impl_->status_notice; }
std::string RmlRuntime::SettingsFilterForTest() const { return impl_->settings_filter; }
std::string RmlRuntime::MapsFilterForTest() const { return impl_->maps_filter; }
std::string RmlRuntime::MapsModeFilterForTest() const { return impl_->maps_mode_filter; }
void RmlRuntime::SetMapsModeFilterForTest(const std::string &mode)
{
    if (!impl_->initialized) return;
    std::string m = (mode == "sp" || mode == "mp") ? mode : "all";
    impl_->SetBound(impl_->maps_mode_filter, m, "maps_mode_filter");
    impl_->maps_list.offset = 0;
    impl_->maps_filter_dirty = true;
    impl_->RebuildMapsWindow();
}
int RmlRuntime::VisibleMapsCountForTest() const { return static_cast<int>(impl_->filtered_maps.size()); }

} // namespace fntech2::ui
