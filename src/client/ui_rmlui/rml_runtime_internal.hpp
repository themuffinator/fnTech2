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

#include "rml_runtime.hpp"
#include "rml_console_osk.hpp"
#include "rml_hud_layout.hpp"
#include "rml_interfaces.hpp"
#include "rml_settings_catalog.hpp"
#include "rml_theme.hpp"
#include "rml_virtual_list.hpp"
#include "common/game_ui_spec.h"
#include "client/save_ui.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/DataModelHandle.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementText.h>

#include <climits>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace fntech2::ui {

constexpr size_t kMaxVisibleRows = 8;
constexpr size_t kMaxSettingSlots = 10;
constexpr size_t kSettingsTabGroups = 7; /* 0 = search, 1..6 = tabs 1..6 */
constexpr size_t kSettingsTotalTabs = 9; /* 0..7 + 8 = Key Bindings */
constexpr size_t kMaxKeyBindSlots = 10;
constexpr size_t kMaxEpisodeSlots = 6;
constexpr size_t kMaxFavSlots = 16;
constexpr size_t kMaxStorageSlots = 9;
constexpr size_t kMaxSaveSlots = SAVE_UI_MAX_SLOTS;
constexpr size_t kMaxOnlineSlots = 6;
constexpr double kPrefetchIdleDelaySec = 0.25;

struct KeyBindRowView {
    std::string cmd;
    std::string label;
    std::string desc;
    std::string primary;
    std::string secondary;
};

struct KeyBindSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *label = nullptr;
    Rml::ElementText *desc = nullptr;
    Rml::Element *pri_el = nullptr;
    Rml::ElementText *pri_txt = nullptr;
    Rml::Element *sec_el = nullptr;
    Rml::ElementText *sec_txt = nullptr;
    bool visible = false;
    bool pri_unbound = false;
    bool sec_unbound = false;
    bool capturing = false;
    std::string cached_label;
    std::string cached_desc;
    std::string cached_pri;
    std::string cached_sec;
};

struct EpisodeSlotDom {
    Rml::Element *btn = nullptr;
    Rml::ElementText *label = nullptr;
    bool visible = false;
    std::string cached_label;
};

struct FavSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *slot_lbl = nullptr;
    Rml::ElementText *addr = nullptr;
    bool visible = false;
    std::string cached_slot;
    std::string cached_addr;
};

struct SettingSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *label = nullptr;
    Rml::ElementText *desc = nullptr;
    Rml::ElementText *val = nullptr;
    Rml::Element *reset = nullptr;
    Rml::Element *prev = nullptr;
    Rml::Element *next = nullptr;
    bool visible = false;
    bool disabled = false;
    bool modified = false;
    std::string cached_label;
    std::string cached_desc;
    std::string cached_val;
};

struct CachedSettingRow : SettingRowView {
    const SettingDef *definition = nullptr;
    experience_preset_t preset = PRESET_INVALID;
    std::string raw_value;
};

struct StorageSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *label = nullptr;
    Rml::ElementText *path = nullptr;
    Rml::ElementText *size = nullptr;
    bool visible = false;
    std::string cached_label;
    std::string cached_path;
    std::string cached_size;
};

struct MapSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *title = nullptr;
    Rml::ElementText *bsp = nullptr;
    Rml::ElementText *types = nullptr;
    bool visible = false;
    float base_title = -1.0f;
    float base_bsp = -1.0f;
    float base_types = -1.0f;
    std::string cached_title;
    std::string cached_bsp;
    std::string cached_types;
};

struct ServerSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *name = nullptr;
    Rml::ElementText *mod = nullptr;
    Rml::ElementText *map = nullptr;
    Rml::ElementText *players = nullptr;
    Rml::ElementText *ping = nullptr;
    bool visible = false;
    bool selected = false;
    float base_name = -1.0f;
    float base_mod = -1.0f;
    float base_map = -1.0f;
    float base_players = -1.0f;
    float base_ping = -1.0f;
    std::string cached_name;
    std::string cached_mod;
    std::string cached_map;
    std::string cached_players;
    std::string cached_ping;
};

struct DemoSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *name = nullptr;
    Rml::ElementText *ext = nullptr;
    bool visible = false;
    float base_name = -1.0f;
    float base_ext = -1.0f;
    std::string cached_name;
    std::string cached_ext;
};

struct SaveSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *label = nullptr;
    Rml::ElementText *comment = nullptr;
    Rml::Element *load_btn = nullptr;
    Rml::Element *save_col = nullptr;
    Rml::Element *save_btn = nullptr;
    Rml::Element *del_btn = nullptr;
    bool visible = false;
    bool occupied = false;
    bool writable = false;
    bool deletable = false;
    bool save_col_vis = false;
    std::string cached_label;
    std::string cached_comment;
};

struct ModSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *title = nullptr;
    Rml::ElementText *dir = nullptr;
    Rml::ElementText *status = nullptr;
    bool visible = false;
    bool active = false;
    std::string cached_title;
    std::string cached_dir;
    std::string cached_status;
};

struct OnlineLobbySlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *name = nullptr;
    Rml::ElementText *map = nullptr;
    Rml::ElementText *players = nullptr;
    Rml::ElementText *action = nullptr;
    bool visible = false;
    std::string cached_name;
    std::string cached_map;
    std::string cached_players;
    std::string cached_action;
};

struct OnlineMemberSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *name = nullptr;
    Rml::ElementText *plat = nullptr;
    Rml::ElementText *role = nullptr;
    Rml::Element *mute_btn = nullptr;
    Rml::ElementText *mute_txt = nullptr;
    Rml::Element *kick_btn = nullptr;
    bool visible = false;
    bool mute_vis = false;
    bool kick_vis = false;
    std::string cached_name;
    std::string cached_plat;
    std::string cached_role;
    std::string cached_mute;
};

struct OnlineFriendSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *name = nullptr;
    Rml::ElementText *presence = nullptr;
    Rml::Element *invite_btn = nullptr;
    Rml::Element *join_btn = nullptr;
    bool visible = false;
    bool invite_vis = false;
    bool join_vis = false;
    std::string cached_name;
    std::string cached_presence;
};

struct OnlineAddonSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *title = nullptr;
    Rml::ElementText *ver = nullptr;
    Rml::ElementText *size = nullptr;
    Rml::Element *dl_btn = nullptr;
    Rml::ElementText *dl_txt = nullptr;
    bool visible = false;
    bool installed = false;
    std::string cached_title;
    std::string cached_ver;
    std::string cached_size;
    std::string cached_dl;
};

struct ShellDomSlots {
    Rml::Element *backdrop = nullptr;
    Rml::Element *scrim = nullptr;
    Rml::Element *anim_targets[2] = {};
    int anim_target_count = 0;
    Rml::Element *modal_box = nullptr;
    Rml::Element *search_input = nullptr;
    Rml::Element *preview_viewport = nullptr;
    Rml::Element *title_cta_resume = nullptr;
    Rml::Element *title_cta_play = nullptr;
    Rml::Element *mp_panes[4] = {};
    Rml::ElementText *sel_lbl = nullptr;
    Rml::Element *tabs_item = nullptr;
    Rml::ElementText *back_lbl = nullptr;
    Rml::Element *con_item = nullptr;
    Rml::ElementText *right_lbl = nullptr;
    bool title_backdrop = false;
    bool title_backdrop_idle = false;
    bool player_backdrop = false;
    bool in_game_backdrop = false;
    bool tabs_vis = false;
    bool con_vis = false;
    std::string cached_sel;
    std::string cached_back;
    std::string cached_right;
};

struct RmlRuntime::Impl {
    HostCallbacks host;
    PerfStats stats;
    std::unique_ptr<FnSystemInterface> sys_iface;
    std::unique_ptr<FnFileInterface> file_iface;
    std::unique_ptr<FnRenderInterface> render_iface;
    std::unique_ptr<DecoratorSdfPanelInstancer> sdf_instancer;
    std::unique_ptr<Rml::EventListener> anim_end_listener;
    std::unordered_set<Rml::Element *> anim_cleaners_bound;
    bool suppress_next_slash_char = false;

    /* Active profile spec & resolved theme tokens */
    const fntech2_game_ui_spec_t *ui_spec = nullptr;
    ResolvedThemeTokens active_theme{};
    std::string applied_theme_sig;
    bool theme_initialized = false;
    bool media_pending = false;
    struct PendingStyle {
        Rml::SharedPtr<Rml::StyleSheetContainer> sheet;
        bool reload = false;
    };
    std::unordered_map<Rml::ElementDocument *, PendingStyle> pending_styles;

    /* Pre-allocated DOM slot handles (zero data-for churn) */
    Rml::Element *settings_preset_cards[PRESET_COUNT] = {};
    int active_preset_dom_idx = -1;

    SettingSlotDom tab_setting_slots[kSettingsTabGroups][kMaxSettingSlots];
    Rml::Element *settings_tab_btns[kSettingsTotalTabs] = {};
    Rml::Element *settings_panes[kSettingsTotalTabs + 1] = {}; /* 0..8 = tabs, 9 = search */
    Rml::Element *settings_pagers[kSettingsTabGroups] = {};
    Rml::ElementText *settings_pager_lbls[kSettingsTabGroups] = {};
    std::string settings_pager_cache[kSettingsTabGroups];
    bool settings_pager_vis[kSettingsTabGroups] = {};
    std::vector<CachedSettingRow> tab_settings[kSettingsTabGroups];
    std::string tab_subcats[kSettingsTabGroups] = { "all", "all", "all", "all", "all", "all", "all" };
    int tab_offsets[kSettingsTabGroups] = {};
    bool tab_populated[kSettingsTabGroups] = {};
    bool tab_slots_inited[kSettingsTabGroups] = {};
    bool tab_geometry_pending[kSettingsTabGroups] = {};
    int active_settings_pane = -1;
    int active_settings_btn = -1;

    /* Key Bindings (Tab 8 — lazily initialized 10-slot virtualized list) */
    KeyBindSlotDom keybind_slots[kMaxKeyBindSlots];
    Rml::Element *keybind_pager = nullptr;
    Rml::ElementText *keybind_pager_lbl = nullptr;
    std::string keybind_pager_cache;
    bool keybind_pager_vis = false;
    bool keybind_slots_inited = false;
    std::string keybind_cat = "all";
    int keybind_offset = 0;
    std::vector<KeyBindRowView> keybind_rows;
    bool bind_capture_active = false;
    std::string bind_capture_cmd;
    std::string bind_capture_label;

    /* Episodes (Campaigns) & Favorites (Multiplayer Address Book) */
    EpisodeSlotDom episode_slots[kMaxEpisodeSlots];
    std::vector<EpisodeItem> episodes;
    int episodes_count = 0;

    FavSlotDom fav_slots[kMaxFavSlots];
    std::vector<std::pair<int, std::string>> fav_entries; /* (adr_idx, addr) */
    int favs_count = 0;
    std::string fav_new_addr;

    StorageSlotDom storage_slots[kMaxStorageSlots];
    MapSlotDom map_slots[kMaxVisibleRows];
    ServerSlotDom server_slots[kMaxVisibleRows];
    DemoSlotDom demo_slots[kMaxVisibleRows];
    SaveSlotDom save_slots[kMaxSaveSlots];
    ModSlotDom mod_slots[kMaxVisibleRows];
    OnlineLobbySlotDom online_lobby_slots[kMaxOnlineSlots];
    OnlineMemberSlotDom online_member_slots[kMaxOnlineSlots];
    OnlineFriendSlotDom online_friend_slots[kMaxOnlineSlots];
    OnlineAddonSlotDom online_addon_slots[kMaxOnlineSlots];
    bool online_mp_slots_inited = false;
    bool online_addon_slots_inited = false;

    VirtualListController maps_list;
    VirtualListController servers_list;
    VirtualListController demos_list;

    bool settings_has_paging = false;
    std::string settings_window_label;
    int maps_visible_count = 0;
    int demos_visible_count = 0;
    int mods_visible_count = 0;

    Rml::Context *context = nullptr;
    Rml::DataModelHandle model_handle;
    std::unordered_map<std::string, Rml::ElementDocument *> docs;
    std::unordered_map<std::string, ShellDomSlots> shell_slots;
    std::unordered_set<std::string> fallback_screens;
    Rml::ElementDocument *hud_doc = nullptr;
    std::unique_ptr<RetainedConsoleOsk> con_osk;

    bool initialized = false;
    bool rml_global_init = false;
    bool menu_open = false;
    std::string active_screen;
    std::vector<std::string> screen_stack;

    int width = 1280;
    int height = 720;
    float dpi_scale = 1.0f;

    /* Zero-layout-at-rest & idle prefetch state */
    bool dirty_layout = true;
    bool pointer_down = false;
    bool using_gamepad = false;
    double last_activity_sec = 0.0;
    size_t prefetch_cursor = 0;
    bool fonts_loaded = false;
    bool defaults_seeded_for_profile = false;

    /* Bound model state (dirty-checked before notifying RmlUi) */
    std::string profile_key = "q2";
    std::string profile_title = "Quake II";
    std::string brand_subtitle = "id Tech 2";
    std::string theme_family_label = "Industrial";
    bool has_brand_emblem = false;
    std::string emblem_src;
    bool has_game_logo = false;
    std::string logo_src;
    std::string logo_w_dp = "320dp";
    std::string logo_h_dp = "96dp";
    std::string renderer_label = "OpenGL";
    std::string version_str = "fnTech2";
    std::string resolution_label = "1280x720";
    std::string active_game_dir = "baseq2";
    std::string base_game_dir = "baseq2";
    bool is_mod_active = false;
    std::string preset_key = "balanced";
    std::string preset_badge = "Balanced";
    std::string hud_mode_label = "Classic";
    std::string hero_heading = "Ready to Play";
    std::string hero_subtitle = "Select a campaign, server, or experience preset.";
    std::string status_notice = "All changes saved cleanly.";
    std::string play_cta_label = "Continue / Quick Play";
    std::string campaigns_title = "Campaigns & Maps";
    std::string campaigns_title_upper = "CAMPAIGNS & MAPS";
    std::string mods_empty_hint = "Place compatible mod directories inside your game basedir.";
    std::string demos_empty_hint = "Record a demo with `record <name>` or place demo files under `demos/`.";
    std::string mp_nav_label = "Multiplayer & Bots";
    std::string mp_screen_title = "MULTIPLAYER & BOTS";
    std::string mp_host_tab_label = "Create Server & Bots";
    std::string mp_host_heading = "Host Match with Zero-Authoring Recast/Detour Bots";
    std::string mp_host_subtitle = "Configure match rules and runtime bot count/skill without console commands.";
    std::string pause_session_label = "PAUSED  \xC2\xB7  IN SESSION";
    bool in_game = false;
    bool quit_modal_open = false;

    /* Capability flags bound to RML data model */
    bool cap_campaigns = true;
    bool cap_career = false;
    bool career_focus_pending = false;
    int career_choice = 1;
    std::string career_icon;
    std::string career_page = "main";
    std::string career_effects = "0%", career_music = "0%";
    std::string career_sensitivity, career_sensitivity_bar = "0%";
    std::string career_invert, career_gamepad;
    bool load_only = false;
    bool cap_skirmish_primary = false;
    bool cap_multiplayer = true;
    bool cap_bots = true;
    bool cap_saves = true;
    bool cap_quicksave = true;
    bool cap_mods = true;
    bool cap_demos = true;
    bool cap_player_setup = true;
    bool cap_player_model_3d = true;
    bool cap_player_colors_q1 = false;
    bool cap_player_class_h2 = false;
    bool cap_player_hand = true;
    bool cap_player_railcolor = true;
    bool cap_online_services = false;
    bool is_player_3d_screen = false;

    /* Accessibility */
    bool opaque_backing = false;
    bool high_contrast = false;
    bool reduced_motion = false;
    int text_scale_idx = 0; /* 0=100%, 1=125%, 2=150%, 3=175%, 4=200% */

    /* Contextual prompt bar (shared in shell.rml) */
    std::string prompt_select = "Enter";
    std::string prompt_back = "Esc";
    std::string prompt_tabs = "1-8";
    std::string prompt_device = "Keyboard / Mouse";
    std::string prompt_select_label = "Select";
    std::string prompt_back_label = "Back";
    bool prompt_tabs_visible = false;
    bool prompt_console_visible = true;
    std::string prompt_right = "Input: Keyboard / Mouse  |  UI: Modern RmlUi";

    /* Settings state & transaction */
    int settings_tab = 0;
    std::string settings_filter;
    std::string prev_settings_filter;
    bool gp_tester_open = false;
    std::vector<SettingRowView> visible_settings;
    std::vector<std::string> audio_devices;
    std::vector<std::string> hrtf_profiles;
    std::vector<std::pair<int, std::string>> displays;
    std::string now_playing_label = "No track playing";
    bool now_playing_paused = false;
    std::vector<std::pair<int, std::string>> gamepads;
    std::string gp_status_title = "No Controller Detected";
    std::string gp_status_meta = "Connect an Xbox, DualSense, Switch Pro, or Steam Deck controller via USB or Bluetooth.";
    std::string gp_battery_pill = "Disconnected";
    bool gp_low_battery = false;
    std::string gp_sticks_label = "L (0.00, 0.00)  |  R (0.00, 0.00)";
    std::string gp_gyro_label = "Gyro: Unavailable";
    std::string gp_cal_label = "Calibration: Ready";
    std::string gp_rumble_label = "Haptics: Idle";
    std::string gp_dz_l_pct = "15%";
    std::string gp_dz_r_pct = "15%";
    std::string gp_out_off = "2dp";
    std::string gp_out_sz = "88dp";
    std::string gp_dz_l_off = "39dp";
    std::string gp_dz_l_sz = "14dp";
    std::string gp_dz_r_off = "39dp";
    std::string gp_dz_r_sz = "14dp";
    std::string gp_dot_lx = "41dp";
    std::string gp_dot_ly = "41dp";
    std::string gp_dot_rx = "41dp";
    std::string gp_dot_ry = "41dp";
    std::string gp_l_coord = "(+0.00, +0.00)";
    std::string gp_r_coord = "(+0.00, +0.00)";
    std::string gp_lt_pct = "0%";
    std::string gp_rt_pct = "0%";
    std::string gp_lt_width = "0%";
    std::string gp_rt_width = "0%";
    int gp_buttons_mask = 0;
    bool gp_btn[16] = {};
    std::string gp_lbl_south = "A";
    std::string gp_lbl_east = "B";
    std::string gp_lbl_west = "X";
    std::string gp_lbl_north = "Y";
    std::string gp_lbl_lb = "LB";
    std::string gp_lbl_rb = "RB";
    std::string gp_lbl_lt = "LT";
    std::string gp_lbl_rt = "RT";
    std::string gp_lbl_back = "View";
    std::string gp_lbl_start = "Menu";
    std::string gp_gt[16] = {
        "2dp", "2dp", "2dp", "2dp", "2dp", "2dp", "2dp", "2dp",
        "2dp", "2dp", "2dp", "2dp", "2dp", "2dp", "2dp", "2dp"
    };
    std::string storage_mode_label = "normal";
    std::string storage_cache_summary = "0 cache file(s) (0 B)";
    std::vector<StorageRowView> storage_rows;
    settings_tx_t tx;
    bool tx_dirty = false;
    bool tx_awaiting_confirm = false;
    int tx_countdown = 15;

    /* Campaigns / Maps (virtualized) */
    int skill_count = 4;
    std::string skill_label_0 = "Easy";
    std::string skill_label_1 = "Medium";
    std::string skill_label_2 = "Hard";
    std::string skill_label_3 = "Nightmare";
    int skill_level = 1;
    std::string skill_label = "Medium";
    std::string maps_filter;
    std::string prev_maps_filter;
    std::string maps_mode_filter = "all";
    std::vector<MapItem> all_maps;
    std::vector<size_t> filtered_maps;
    bool maps_filter_dirty = true;
    std::vector<MapItem> vis_maps;
    std::string maps_total_label = "0 maps";
    std::string maps_window_label = "0 / 0";
    std::string selected_map_bsp;
    std::string selected_map_title;
    std::string selected_map_types;
    std::string selected_map_levelshot;
    bool selected_map_has_levelshot = false;

    /* Multiplayer & Bots (virtualized) */
    int mp_tab = 0;
    int gametype_count = 4;
    std::string servers_filter;
    std::string prev_servers_filter;
    bool srv_non_empty = false;
    bool srv_not_full = false;
    bool srv_no_password = false;
    bool srv_low_ping = false;
    bool srv_compat_only = false;
    std::string selected_server_addr;
    std::string selected_server_title;
    std::string selected_server_meta;
    std::string selected_server_roster;
    std::string selected_server_rules;
    bool selected_server_valid = false;
    bool selected_server_full = false;
    std::string direct_connect_addr = "127.0.0.1:27910";
    std::vector<ServerItem> all_servers;
    std::unordered_map<std::string, size_t> server_index_by_addr;
    std::vector<size_t> filtered_servers;
    bool servers_filter_dirty = true;
    bool servers_window_pending = false;
    double last_servers_rebuild_sec = -10.0;
    std::vector<ServerItem> vis_servers;
    std::string servers_total_label = "0 servers";
    std::string servers_window_label = "0 / 0";
    std::string host_map = "q2dm1";
    std::string host_map_title;
    std::string host_map_types;
    std::string host_map_levelshot;
    bool host_map_has_levelshot = false;
    std::string prev_host_map;
    std::string host_hostname = "fnTech2 Server";
    std::string prev_host_hostname = "fnTech2 Server";
    int host_rules = 0;
    std::string host_rules_label = "Deathmatch";
    int host_maxclients = 8;
    int host_fraglimit = 20;
    int host_timelimit = 15;
    std::string host_fraglimit_label = "20";
    std::string host_timelimit_label = "15 min";
    int host_dmflags = 16;
    bool dmf_falling = true;
    bool dmf_weapstay = false;
    bool dmf_instant = true;
    bool dmf_powerups = true;
    bool dmf_health = true;
    bool dmf_armor = true;
    bool dmf_farthest = false;
    bool dmf_samemap = false;
    bool dmf_forcerespawn = false;
    bool dmf_infammo = false;
    bool dmf_fixedfov = false;
    bool dmf_quaddrop = false;
    int host_bots = 4;
    int host_bot_skill = 3;
    std::string host_bot_skill_label = "Veteran (3)";
    int host_bot_autofill = 0;
    std::string host_bot_autofill_label = "Off";
    int host_comp_ruleset = 0; /* 0=open, 1=standard, 2=strict */
    std::string host_comp_ruleset_label = "Open";
    bool host_antilag = false;
    std::string host_antilag_label = "Off";
    int host_lobby_access = 0; /* 0=Local Only, 1=Public, 2=Friends Only, 3=Private */
    std::string host_lobby_access_label = "Local Only";
    bool host_lobby_crossplay = true;
    std::string host_lobby_crossplay_label = "Enabled";

    /* Optional rerelease online services state (q1re / q2re) */
    OnlineSnapshot online_snap{};
    bool online_any_loaded = false;
    bool online_platform_loaded = false;
    bool online_platform_logged_on = false;
    bool online_service_loaded = false;
    bool online_signed_in = false;
    bool online_in_lobby = false;
    bool online_is_host = false;
    bool online_can_signin = false;
    bool online_can_search_lobbies = false;
    bool online_can_host_lobby = false;
    bool online_has_chat = false;
    bool online_has_voice = false;
    bool online_voice_tx = false;
    bool online_has_friends = false;
    bool online_has_overlay = false;
    bool online_has_addons = false;
    std::string online_platform_label = "Platform: Offline";
    std::string online_session_label = "Crossplay: Offline";
    std::string online_title_badge;
    std::string online_room_code;
    std::string online_active_lobby_title = "Active Lobby";
    std::string online_active_lobby_meta;
    std::string online_voice_label = "Mic: Muted";
    std::string online_join_code_input;
    std::string online_chat_input;
    bool online_filter_crossplay = false;
    bool online_filter_not_full = false;
    std::vector<OnlineLobbyItem> online_lobbies;
    std::vector<OnlineMemberItem> online_members;
    std::vector<OnlineFriendItem> online_friends;
    std::vector<OnlineAddonItem> online_addons;
    int online_lobbies_count = 0;
    int online_members_count = 0;
    int online_friends_count = 0;
    int online_addons_count = 0;
    int mods_tab = 0;

    /* Saves (virtualized) */
    std::vector<SaveItem> vis_saves;
    bool save_modal_open = false;
    std::string save_modal_action;
    std::string save_modal_slot;
    std::string save_modal_title;
    std::string save_modal_body;
    std::string save_modal_confirm_label = "Confirm";

    /* Demos (virtualized) */
    std::string demos_filter;
    std::string prev_demos_filter;
    std::vector<DemoItem> all_demos;
    std::vector<size_t> filtered_demos;
    bool demos_filter_dirty = true;
    std::vector<DemoItem> vis_demos;
    std::string demos_total_label = "0 demos";
    std::string demos_window_label = "0 / 0";
    bool demo_recording = false;
    bool demo_playing = false;
    bool demo_paused = false;
    std::string demo_record_name = "demo1";

    /* Throttling & HUD value caches */
    double last_gp_poll_sec = -10.0;
    uint32_t hud_pref_poll_frames = 16;
    double last_career_refresh_sec = -1.0;

    /* Visual HUD Designer state (hud_editor screen) */
    struct HudEditorState {
        bool active = false;
        HudLayoutPlan draft_plan{};
        HudLayoutPlan orig_plan{};
        std::vector<std::pair<const char *, std::string>> orig_cvars;
        HudWidgetId selected = HudWidgetId::Vitals;
        int preview_scenario = 0; /* 0=normal, 1=combat_low, 2=chat_scroll, 3=all_overlays */
        bool show_grid = true;
        bool show_safe_frame = true;
        std::string active_preset_id = "default";
        Rml::ElementDocument *doc = nullptr;
        Rml::Element *canvas = nullptr;
        Rml::Element *canvas_zones[static_cast<size_t>(HudZone::Count)] = {};
        Rml::Element *canvas_pads[static_cast<size_t>(HudZone::Count)] = {};
        Rml::Element *canvas_widgets[static_cast<size_t>(HudWidgetId::Count)] = {};
        Rml::Element *canvas_wbar_bottom = nullptr;
        Rml::Element *canvas_wbar_right = nullptr;
        Rml::Element *canvas_wbar_q3 = nullptr;
        Rml::Element *canvas_safe_box = nullptr;
        Rml::Element *canvas_grid = nullptr;
        Rml::Element *widget_list_btns[static_cast<size_t>(HudWidgetId::Count)] = {};
        Rml::Element *zone_btns[static_cast<size_t>(HudZone::Count)] = {};
        Rml::Element *preset_btns[6] = {};
        Rml::Element *scen_btns[4] = {};
    } hud_editor;

    /* Bound HUD Designer labels */
    std::string he_sel_name = "Vitals (Health / Armor)";
    std::string he_sel_desc;
    std::string he_sel_zone = "Bottom Left";
    std::string he_sel_vis = "Visible";
    std::string he_sel_scale = "100%";
    std::string he_hud_mode_lbl = "Modern";
    std::string he_hud_font_lbl = "Modern Sans";
    std::string he_hud_bg_lbl = "Game Themed";
    std::string he_hud_accent_lbl = "Game Theme";
    std::string he_hud_bars_lbl = "Slim Line";
    std::string he_hud_scale_lbl = "100%";
    std::string he_hud_safe_lbl = "2%";
    std::string he_hud_alpha_lbl = "100%";
    std::string he_wbar_lbl = "Quake 3 Style";
    std::string he_chat_mode_lbl = "Retained";
    std::string he_chat_lines_lbl = "6 Lines";
    std::string he_chat_width_lbl = "Standard";
    std::string he_chat_ts_lbl = "On";
    std::string he_chat_notify_lbl = "Chat + Notices";
    std::string he_map_lbl = "Always";
    std::string he_grid_lbl = "On";
    std::string he_status_lbl = "Click any widget on the canvas, then click a snap zone to move it.";

    /* Cached HUD DOM element pointers & dirty trackers (zero resting layout passes) */
    struct HudDomCache {
        bool bound = false;
        HudLayoutPlan plan{};
        std::string aspect = "auto";
        bool minimal = false;
        bool competitive = false;
        bool compact = false;
        bool bars_enabled = true;
        bool show_extras = true;
        float scale = 1.0f;
        Rml::Element *root = nullptr;
        Rml::Element *row_mid = nullptr;
        Rml::Element *zone[static_cast<size_t>(HudZone::Count)] = {};
        Rml::Element *widget[static_cast<size_t>(HudWidgetId::Count)] = {};
        Rml::Element *vitals_pair = nullptr;
        Rml::Element *wb_spacer = nullptr;
        Rml::Element *map_chip = nullptr;
        Rml::Element *stealth_wrap = nullptr;
        Rml::Element *stealth_lbl = nullptr;
        Rml::Element *stealth_pct = nullptr;
        Rml::Element *stealth_fill = nullptr;
        Rml::Element *sidekick[2] = {};
        Rml::Element *banner_wrap = nullptr;
        Rml::Element *banner_1 = nullptr;
        Rml::Element *banner_2 = nullptr;
        Rml::Element *boss_wrap = nullptr;
        Rml::Element *boss_name = nullptr;
        Rml::Element *boss_val = nullptr;
        Rml::Element *boss_fill = nullptr;
        Rml::Element *telem_row = nullptr;
        Rml::Element *telem_clock = nullptr;
        Rml::Element *telem_speed = nullptr;
        Rml::Element *telem_ping = nullptr;
        Rml::Element *telem_fps = nullptr;
        Rml::Element *telem_kills = nullptr;
        Rml::Element *extra_tr = nullptr;
        Rml::Element *now_playing = nullptr;
        Rml::Element *cp_wrap = nullptr;
        Rml::Element *cp_text = nullptr;
        Rml::Element *subtitles = nullptr;
        Rml::Element *sub_line[4] = {};
        Rml::Element *dlg_panel = nullptr;
        Rml::Element *dlg_speaker = nullptr;
        Rml::Element *dlg_line1 = nullptr;
        Rml::Element *dlg_line2 = nullptr;
        Rml::Element *interact_pill = nullptr;
        Rml::Element *extras_row = nullptr;
        Rml::Element *badge[6] = {};
        Rml::Element *weapon_line = nullptr;
        Rml::Element *party_dock = nullptr;
        Rml::Element *party_card[3] = {};
        Rml::Element *party_name[3] = {};
        Rml::Element *party_lvl[3] = {};
        Rml::Element *party_hp_fill[3] = {};
        Rml::Element *party_hp_val[3] = {};
        Rml::Element *party_nrg_fill[3] = {};
        Rml::Element *party_nrg_val[3] = {};
        Rml::Element *bottom_dock = nullptr;
        Rml::Element *group_left = nullptr;
        Rml::Element *group_right = nullptr;
        Rml::Element *slot_card[FNTECH2_UI_MAX_HUD_SLOTS] = {};
        Rml::Element *slot_lbl[FNTECH2_UI_MAX_HUD_SLOTS] = {};
        Rml::Element *slot_val[FNTECH2_UI_MAX_HUD_SLOTS] = {};
        Rml::Element *slot_sub[FNTECH2_UI_MAX_HUD_SLOTS] = {};
        Rml::Element *slot_bar[FNTECH2_UI_MAX_HUD_SLOTS] = {};
        Rml::Element *slot_fill[FNTECH2_UI_MAX_HUD_SLOTS] = {};

        /* Retained Chat & Notification Feed DOM pointers */
        Rml::Element *chat_box = nullptr;
        Rml::Element *chat_head = nullptr;
        Rml::Element *chat_head_lbl = nullptr;
        Rml::Element *chat_head_hint = nullptr;
        Rml::Element *chat_scroll_track = nullptr;
        Rml::Element *chat_scroll_fill = nullptr;
        Rml::Element *chat_row[kHudMaxChatLines] = {};
        Rml::Element *chat_ts[kHudMaxChatLines] = {};
        Rml::Element *chat_tag[kHudMaxChatLines] = {};
        Rml::Element *chat_spk[kHudMaxChatLines] = {};
        Rml::Element *chat_msg[kHudMaxChatLines] = {};
        Rml::Element *chat_in_wrap = nullptr;
        Rml::Element *chat_in_mode = nullptr;
        Rml::Element *chat_in_pre = nullptr;
        Rml::Element *chat_in_caret = nullptr;
        Rml::Element *chat_in_post = nullptr;
        Rml::Element *chat_in_ph = nullptr;

        /* Dirty-check mirrors */
        int last_pad_l_dp = -1;
        int last_pad_r_dp = -1;
        int last_pad_t_dp = -1;
        int last_pad_b_dp = -1;
        int last_alpha_q = -1;
        int last_sub_mb_dp = -1;
        int last_wb_right_dp = -1;
        std::string last_root_cls;
        std::string last_map_text;
        std::string last_telem_fps_txt;
        std::string last_telem_clock_txt;
        std::string last_telem_speed_txt;
        std::string last_telem_ping_txt;
        std::string last_np_text;
        std::string last_sub_text[4];
        std::string last_slot_lbl_txt[FNTECH2_UI_MAX_HUD_SLOTS];
        std::string last_slot_val_txt[FNTECH2_UI_MAX_HUD_SLOTS];
        std::string last_chat_cls;
        bool last_chat_vis = false;
        bool last_chat_head_vis = false;
        std::string last_chat_head_lbl;
        std::string last_chat_head_hint;
        int last_chat_scroll_pct = -1;
        HudChatLine last_chat_row[kHudMaxChatLines];
        int last_chat_row_alpha_q[kHudMaxChatLines] = {
            -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1
        };
        bool last_chat_in_vis = false;
        bool last_chat_in_team = false;
        std::string last_chat_in_text;
        int last_chat_in_cursor = -1;
        bool last_cp_bottom = false;
        bool last_map_vis = false;
        bool last_stealth_vis = false;
        std::string last_stealth_lbl;
        int last_stealth_pct = -1;
        std::string last_sidekick[2];
        bool last_banner_vis = false;
        std::string last_banner_1;
        std::string last_banner_2;
        bool last_boss_vis = false;
        std::string last_boss_name;
        std::string last_boss_val;
        int last_boss_pct = -1;
        bool last_telem_vis = false;
        bool last_telem_clock_vis = false;
        bool last_telem_speed_vis = false;
        bool last_telem_ping_vis = false;
        std::string last_telem_ping_cls;
        bool last_telem_fps_vis = false;
        std::string last_telem_kills;
        std::string last_extra_tr;
        bool last_np_vis = false;
        bool last_cp_vis = false;
        std::string last_cp_text;
        int last_cp_alpha_q = -1;
        bool last_sub_vis = false;
        bool last_sub_line_vis[4] = {};
        bool last_dlg_vis = false;
        std::string last_dlg_speaker;
        std::string last_dlg_line1;
        std::string last_dlg_line2;
        std::string last_interact;
        bool last_extras_vis = false;
        std::string last_badge_txt[6];
        std::string last_badge_cls[6];
        std::string last_weapon_line;
        int last_party_count = -1;
        HudPartyMemberView last_party[3];
        bool last_party_valid[3] = {};
        bool last_vitals_vis = true;
        bool last_group_left_vis = true;
        bool last_group_right_vis = true;
        bool last_slot_vis[FNTECH2_UI_MAX_HUD_SLOTS] = {};
        std::string last_slot_tone[FNTECH2_UI_MAX_HUD_SLOTS];
        std::string last_slot_sub[FNTECH2_UI_MAX_HUD_SLOTS];
        int last_slot_bar_pct[FNTECH2_UI_MAX_HUD_SLOTS] = { -2, -2, -2, -2, -2 };
    } hud_dom;

    /* Mods */
    std::vector<ModItem> vis_mods;

    /* Player Setup (Q2 3D, Q1/QW Shirt & Pants, Hexen II/HW Hero Class) */
    std::string player_name = "Player";
    std::string prev_player_name = "Player";
    std::string player_model = "male";
    std::string player_skin = "grunt";
    std::string player_gender = "male";
    std::string player_vwep_label = "On";
    int player_hand = 0;
    std::string player_hand_label = "Right";
    std::string player_rail_color = "blue";
    std::string player_rail_spiral_color = "blue";
    int player_q1_shirt = 0;
    int player_q1_pants = 0;
    std::string player_q1_shirt_label = "0: Steel";
    std::string player_q1_pants_label = "0: Steel";
    std::string player_q1_shirt_hex = "#8a8a8a";
    std::string player_q1_pants_hex = "#8a8a8a";
    int player_h2_class_id = 1;
    std::string player_h2_class_name = "Paladin";
    std::string player_h2_portrait_src;
    bool player_h2_has_portrait = false;
    std::vector<std::string> player_models;
    std::vector<std::string> player_skins;

    /* Modern HUD declarative 1-5 stat slots */
    int hud_slot_count = 3;
    std::string hud_slot_lbl[FNTECH2_UI_MAX_HUD_SLOTS] = { "HEALTH", "ARMOR", "AMMO", "", "" };
    std::string hud_slot_val[FNTECH2_UI_MAX_HUD_SLOTS] = { "100", "0", "0", "0", "0" };
    std::string hud_fps_label = "60 FPS";
    std::string hud_ping_label;
    std::string hud_speed_label;
    std::string hud_clock_label;
    std::string hud_map_label;
    std::string hud_now_playing;
    std::string hud_subtitle_line;
    std::string hud_subtitle_line_1;
    std::string hud_subtitle_line_2;
    std::string hud_subtitle_line_3;

    /* Shared helpers (implemented across rml_runtime.cpp and rml_screens.cpp) */
    template <typename T>
    void SetBound(T &field, const T &val, const char *var_name)
    {
        if (field != val) {
            field = val;
            if (model_handle) model_handle.DirtyVariable(var_name);
            dirty_layout = true;
        }
    }

    presets_host_t MakePresetsHost();
    presets_host_t MakeEffectivePresetsHost();
    std::string GetCvar(const char *name, const char *fallback = "") const;
    std::string EffectiveCvar(const char *name, const char *fallback = "") const;
    void SetCvar(const char *name, const char *val);
    std::string ActivePromptStyleKey() const;
    void UpdatePromptGlyphs();
    void UpdateShellPromptForScreen();
    void RefreshProfileCapabilitiesAndTheme();
    void RefreshSkillLabels();
    void RefreshCoreState();
    void DeferDocumentStyles(bool reload);
    bool ApplyDocumentStyle(Rml::ElementDocument *doc);
    bool RefreshHudPreferences();
    void RefreshCareerControls();
    void PlayMenuSound(const char *sound);
    void AnimateEntrance(Rml::Element *el, float dx_dp, float dy_dp, float start_scale,
                         float start_opacity, float duration_sec, float delay_sec = 0.0f);
    void TriggerScreenEntrance(Rml::ElementDocument *doc, const std::string &screen, bool is_back);
    void TriggerPaneEntrance(Rml::Element *pane, float dx_dp = 10.0f, float dy_dp = 0.0f);
    void TriggerModalEntrance(Rml::ElementDocument *doc);

    /* Screen controllers & DOM population (rml_screens.cpp) */
    std::vector<std::pair<std::string, std::string>> ChoicesForSetting(const SettingDef &def, const std::string &cur) const;
    void RefreshDisplayList();
    void RefreshAudioStatus();
    void RefreshGamepadStatus(bool refresh_devices);
    void ResetAllSlotCaches();
    void ResetSlotBaselines();
    void InitPresetCards(Rml::ElementDocument *doc);
    void SyncActivePresetVisuals();
    void InitSettingSlotGroup(Rml::ElementDocument *doc, size_t group,
                              const char *host_id, const char *pager_id, const char *pager_lbl_id);
    bool EnsureSettingSlotGroup(size_t group);
    void ReleaseHiddenSettingRows();
    bool EnsureKeyBindSlots();
    void RebuildKeyBinds();
    void SyncKeyBindSlots();
    void SyncEpisodeSlots();
    bool RefreshFavorites();
    bool SyncFavSlots();
    void SyncDmFlagsFromInt(int flags);
    void SyncSettingsTabVisibility(bool force_all = false);
    void SelectSettingsTab(int tab);
    void RefreshSettingsTab();
    void InitDocumentSlots(const std::string &screen, Rml::ElementDocument *doc);
    void SyncStorageSlots();
    void SyncSettingsGroupSlots(int group);
    void SyncSettingsSlots();
    bool SyncMapSlots();
    bool SyncServerSlots();
    bool SyncDemoSlots();
    bool SyncSaveSlots();
    bool SyncModSlots();
    void RefreshOnlineState(bool fetch_lists);
    bool EnsureOnlineMpSlots();
    bool EnsureOnlineAddonSlots();
    bool SyncOnlineLobbySlots();
    bool SyncOnlineMemberSlots();
    bool SyncOnlineFriendSlots();
    bool SyncOnlineAddonSlots();
    void StepHostField(const std::string &field, int delta);
    void RefreshStorageInfo();
    std::string CurrentSettingValue(const SettingDef &def) const;
    void RebuildSettingsGroup(int group, bool force);
    void RebuildSettingsRows();
    void UpdateMapPreviewByBsp(const std::string &bsp, bool for_host);
    void RebuildMapsWindow();
    void RebuildServersWindow();
    void RebuildDemosWindow();
    void RefreshScreenData(const std::string &screen);
    void HandleAction(const std::string &act);
    void ApplyPreset(const std::string &key);
    void StepSetting(const std::string &key, int dir);
    void ResetSetting(const std::string &key);
    void StepPlayer(const std::string &field, int dir);

    /* Visual HUD Designer controller (rml_screens.cpp) */
    void InitHudEditorSlots(Rml::ElementDocument *doc);
    void OpenHudEditorSession();
    void SyncHudEditorView();
    void HudEditorSelectWidget(HudWidgetId id);
    void HudEditorMoveSelectedToZone(HudZone z);
    void HudEditorToggleSelectedVis();
    void HudEditorStepSelectedScale(int dir);
    void HudEditorApplyPreset(const std::string &preset_id);
    void HudEditorCommitDraft();
    void HudEditorRevertDraft();
    void HudEditorResetAll();
    void HudEditorStepGlobal(const std::string &prop, int dir);

    /* Core document lifecycle (rml_runtime.cpp) */
    Rml::ElementDocument *LoadOrGetDocument(const std::string &screen);
    bool SwitchScreen(const std::string &screen, bool push_history);
    void RegisterDataModel();
    void WarmupFontAtlas();
    void UpdateDpRatio();
    void RunIdlePrefetch(double now_sec);
};

} // namespace fntech2::ui
