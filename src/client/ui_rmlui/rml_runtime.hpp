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

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fntech2::ui {

struct Vertex2D {
    float pos[2];
    float uv[2];
    uint32_t rgba;
};

struct RectPx {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

struct PerfStats {
    double cpu_update_ms = 0.0;
    double cpu_render_ms = 0.0;
    double last_page_open_ms = 0.0;
    uint32_t layout_passes = 0;
    uint32_t geometry_compiles = 0;
    uint32_t raw_draw_calls = 0;
    uint32_t coalesced_draw_calls = 0;
    uint32_t vertices = 0;
    uint32_t texture_uploads = 0;
    uint32_t active_geometries = 0;
    uint32_t active_textures = 0;
    uint32_t prefetched_screens = 0;
};

struct MapItem {
    std::string title;
    std::string bsp;
    std::string types;
    std::string levelshot;
};

struct EpisodeItem {
    std::string id;
    std::string name;
    std::string command;
    bool needs_skill = true;
};

struct DemoStatus {
    bool recording = false;
    bool playing = false;
    bool paused = false;
};

struct ServerItem {
    std::string name;
    std::string mod;
    std::string map;
    std::string players;
    std::string address;
    std::string ruleset;
    std::string roster;
    std::string rules_summary;
    int num_players = 0;
    int max_players = 0;
    int ping = 0;
    int needpass = 0;
    int anticheat = 0;
    bool profile_compat = true;
};

struct SaveItem {
    std::string slot;
    std::string comment;
    std::string label;
    bool occupied = false;
    bool writable = true;
    bool deletable = false;
};

struct DemoItem {
    std::string name;
    std::string ext;
};

struct ModItem {
    std::string title;
    std::string dir;
};

struct OnlineSnapshot {
    bool profile_supports = false;
    bool platform_loaded = false;
    bool platform_logged_on = false;
    bool overlay_active = false;
    uint64_t platform_caps = 0;
    uint64_t account_id = 0;
    std::string persona_name;
    std::string platform_social_id;
    std::string platform_provider;

    bool service_loaded = false;
    bool signed_in = false;
    bool crossplay_enabled = false;
    bool in_lobby = false;
    bool is_lobby_host = false;
    bool voice_transmitting = false;
    uint64_t service_caps = 0;
    std::string display_name;
    std::string platform_tag;
    std::string social_id;
    std::string service_provider;
    std::string active_lobby_id;
    std::string active_room_code;
    std::string active_server_name;
    std::string active_map;
    std::string active_gametype;
    int active_players = 0;
    int active_max_players = 0;
    int active_access = 0;
};

struct OnlineLobbyItem {
    std::string lobby_id;
    std::string room_code;
    std::string server_name;
    std::string host_name;
    std::string map_name;
    std::string gametype;
    std::string mod_dir;
    int current_players = 0;
    int max_players = 0;
    bool crossplay = false;
    bool joinable = true;
    bool has_password = false;
};

struct OnlineMemberItem {
    uint64_t peer_id = 0;
    std::string display_name;
    std::string platform_tag;
    std::string social_id;
    bool is_host = false;
    bool is_local = false;
    bool is_muted = false;
    bool is_speaking = false;
};

struct OnlineFriendItem {
    uint64_t account_id = 0;
    std::string persona_name;
    std::string presence;
    std::string connect_string;
    int persona_state = 0;
    bool in_same_game = false;
};

struct OnlineAddonItem {
    uint64_t addon_id = 0;
    uint64_t size_bytes = 0;
    bool installed = false;
    std::string slug;
    std::string title;
    std::string version;
};

struct StorageRowView {
    int folder_index = 0;
    std::string label;
    std::string path;
    std::string size_label;
};

struct SettingRowView {
    std::string key;
    std::string label;
    std::string desc;
    std::string value_label;
    bool enabled = true;
    bool modified = false;
};

struct HudSlotView {
    std::string label;
    std::string value_text;
    std::string sub_text;
    int value_int = 0;
    float bar_frac = -1.0f;
    std::string tone;
};

struct HudBadgeView {
    std::string text;
    std::string tone;
};

struct HudPartyMemberView {
    std::string name;
    int level = 1;
    int hp = 0;
    int max_hp = 1;
    int nrg = 0;
    int max_nrg = 1;
    bool is_leader = false;
};

static constexpr int kHudMaxChatLines = 12;

struct HudChatLine {
    std::string timestamp;
    std::string text;
    uint8_t kind = 0;   /* 0=chat, 1=team, 2=notify, 3=system */
    float alpha = 1.0f;
};

struct HudSnapshot {
    int health = 100;
    int armor = 0;
    int ammo = 0;
    int slot_count = 0;
    std::string slot_labels[5];
    int slot_values[5] = {};
    int fps = 60;
    int ping_ms = -1;
    int speed_ups = -1;
    std::string clock_label;
    std::string map_label;
    std::string now_playing;
    std::string subtitle_line;
    std::vector<std::string> subtitle_lines;
    bool show_hud = false;

    /* Rich per-game vitals & structured HUD regions */
    int slot_rich_count = 0;
    HudSlotView slots[5];
    int split_left_count = 2;

    std::string stealth_label;
    float stealth_frac = -1.0f;
    std::string sidekick_lines[2];

    std::string banner_line1;
    std::string banner_line2;
    std::string boss_name;
    float boss_frac = -1.0f;
    std::string boss_value_text;
    std::string centerprint_text;
    float centerprint_alpha = 0.0f;

    std::string telem_fps;
    std::string telem_speed;
    std::string telem_timer;
    std::string telem_kills;
    std::string telem_net;
    std::string telem_net_tone;
    std::string top_right_extra;

    int badge_count = 0;
    HudBadgeView badges[6];

    std::string weapon_line;

    int party_count = 0;
    HudPartyMemberView party[3];
    std::string interact_prompt;
    std::string dialogue_speaker;
    std::string dialogue_line1;
    std::string dialogue_line2;

    bool hide_vitals = false;
    HudChatLine chat_lines[kHudMaxChatLines];
    int chat_line_count = 0;
    int chat_scroll = 0;
    int chat_max_scroll = 0;
    int chat_total = 0;
    bool chat_input_open = false;
    bool chat_input_team = false;
    std::string chat_input_text;
    int chat_input_cursor = 0;
    bool chat_show_timestamps = true;
    int chat_width_mode = 1;    /* 0=compact, 1=standard, 2=wide */
    int chat_bg_mode = 0;       /* 0=auto, 1=glass, 2=solid, 3=minimal */
    bool hud_owns_chat = false;
    bool hud_owns_notify = false;

    int demo_bar_h_px = 0;
    int weapon_bar_right_px = 0;
    int weapon_bar_bottom_px = 0;
    float hud_alpha = 1.0f;
    float safe_zone_frac = 0.02f;
};

struct GamepadTelemetry {
    bool connected = false;
    int connected_count = 0;
    int active_index = 0;
    std::string active_name = "No Controller";
    std::string prompt_family = "xbox";
    std::string battery_label = "Disconnected";
    bool has_gyro = false;
    bool has_accel = false;
    bool has_trigger_rumble = false;
    bool has_led = false;
    bool gyro_active = false;
    bool gyro_calibrating = false;
    bool gyro_calibrated = false;
    float gyro_cal_progress = 0.0f;
    float gyro_stability_dps = 0.0f;
    float gyro_yaw_dps = 0.0f;
    float gyro_pitch_dps = 0.0f;
    float left_x = 0.0f;
    float left_y = 0.0f;
    float right_x = 0.0f;
    float right_y = 0.0f;
    float left_trigger = 0.0f;
    float right_trigger = 0.0f;
    float deadzone_left = 0.15f;
    float deadzone_right = 0.15f;
    float outer_deadzone = 0.05f;
    uint32_t buttons_mask = 0;
    float gyro_trace[16] = {};
    uint32_t handover_count = 0;
    uint32_t twin_echoes_ignored = 0;
    bool low_battery_warning = false;
    float rumble_low = 0.0f;
    float rumble_high = 0.0f;
    float rumble_lt = 0.0f;
    float rumble_rt = 0.0f;
    float rumble_dampen = 1.0f;
};

struct ConsoleStateSnapshot {
    std::string text;
    int cursor_pos = 0;
    int sel_start = 0;
    int sel_end = 0;
    bool overstrike = false;
    bool remote_mode = false;
    bool open = false;
    float current_height = 0.0f;
    float dest_height = 0.0f;
    float smooth_display = 0.0f;
    int display_line = 0;
    int total_lines = 0;
    uint32_t log_generation = 0;
    bool has_download = false;
    int download_percent = 0;
    std::string status_line;
    std::string clock_str;
    std::string version_str;
    bool show_version = true;
    bool no_print = false;
    bool completion_popup = true;
    bool command_prefix = false;
    int private_start = -1;
    bool scroll_smooth = true;
    float scroll_smooth_speed = 24.0f;
    int scroll_lines = 6;
    float alpha = 0.94f;
};

struct ConsoleRawLine {
    std::string text;
    std::string timestamp;
    uint8_t color = 7;
    uint32_t seq = 0;
    float notify_alpha = 0.0f;
};

struct ConsoleCvarEntry {
    std::string name;
    std::string value;
    std::string default_value;
    uint32_t flags = 0;
    bool modified = false;
    bool is_private = false;
    bool default_generator = false;
};

/* Engine-neutral gamepad/console/OSK action tokens for RmlRuntime */
enum class GamepadButton : int {
    None = 0,
    South,
    East,
    West,
    North,
    Back,
    Start,
    LeftStickClick,
    RightStickClick,
    LeftShoulder,
    RightShoulder,
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    LeftTrigger,
    RightTrigger
};

struct HostCallbacks {
    std::function<double()> get_time_sec;
    std::function<void(int level, const char *msg)> log;
    std::function<std::string(const char *cvar)> get_cvar;
    std::function<void(const char *cvar, const char *val)> set_cvar;
    std::function<void(const char *cmd)> exec_cmd;
    std::function<std::string()> get_profile_key;
    std::function<std::string()> get_profile_title;
    std::function<std::string()> get_renderer_name;
    std::function<std::string()> get_version_string;
    std::function<std::string()> get_active_game_dir;
    std::function<std::string()> get_base_game_dir;
    std::function<bool()> is_in_game;
    std::function<std::string()> get_current_map_label;
    std::function<bool()> vulkan_compiled;
    std::function<std::string()> get_clipboard;
    std::function<void(const std::string &)> set_clipboard;
    std::function<bool(const std::string &vpath, std::string &out)> load_vfs_file;
    std::function<bool(const std::string &vpath, std::string &out)> load_vfs_file_async;
    std::function<bool(const std::string &vpath)> vfs_file_exists;
    std::function<bool(std::vector<uint8_t> &out_rgba, int &out_w, int &out_h)> extract_classic_conchars;
    std::function<bool(experience_preset_t &out_preset)> run_preset_autodetect;
    std::function<void()> on_close_menu;
    std::function<void()> on_switch_classic;
    std::function<void(const std::string &sound)> play_sound;

    /* Rendering bridge (can be headless/counting doubles in tests/benchmarks) */
    std::function<uint32_t(const Vertex2D *verts, uint32_t nverts,
                           const uint32_t *indices, uint32_t nindices)> compile_geometry;
    std::function<void(uint32_t geom, float tx, float ty, const float *transform_4x4,
                       uint32_t texture, bool premul, const RectPx *scissor)> render_geometry;
    std::function<void(uint32_t geom)> release_geometry;
    std::function<uint32_t(const uint8_t *rgba, int w, int h)> create_texture;
    std::function<uint32_t(const std::string &source, int &out_w, int &out_h)> load_texture;
    std::function<void(uint32_t tex)> release_texture;
    std::function<bool(int &out_w, int &out_h)> get_game_logo_size;
    std::function<void(float x, float y, float w, float h,
                       float radius, float border_width,
                       uint32_t fill_rgba, uint32_t border_rgba, uint32_t glow_rgba,
                       const RectPx *scissor)> render_sdf_panel;
    std::function<uint32_t(const RectPx *scissor)> push_layer;
    std::function<void(uint32_t src_layer, uint32_t dst_layer,
                       bool replace_blend, float opacity,
                       const RectPx *scissor)> composite_layer;
    std::function<void()> pop_layer;
    std::function<bool(void (*fn)(void *ctx), void *ctx)> queue_async_work;

    /* Data providers */
    std::function<std::vector<MapItem>()> fetch_maps;
    std::function<std::vector<EpisodeItem>()> fetch_episodes;
    std::function<DemoStatus()> get_demo_status;
    std::function<void(const std::string &cmd, std::string &primary, std::string &secondary)> get_key_bindings;
    std::function<void(int engine_key, const std::string &cmd)> bind_key_num;
    std::function<void(const std::string &cmd)> unbind_cmd;
    std::function<std::string(int engine_key)> keynum_to_name;
    std::function<std::string(int engine_key)> get_key_binding_cmd;
    std::function<void()> reset_default_binds;
    std::function<std::vector<SaveItem>()> fetch_saves;
    std::function<std::vector<DemoItem>()> fetch_demos;
    std::function<std::vector<ModItem>()> fetch_mods;
    std::function<std::vector<std::string>()> fetch_player_models;
    std::function<std::vector<std::string>(const std::string &model)> fetch_player_skins;
    std::function<std::vector<std::string>()> fetch_audio_devices;
    std::function<std::vector<std::string>()> fetch_hrtf_profiles;
    std::function<std::vector<std::pair<int, std::string>>()> fetch_displays;
    std::function<std::string(bool &out_paused)> get_now_playing;
    std::function<std::vector<std::pair<int, std::string>>()> fetch_gamepads;
    std::function<bool(GamepadTelemetry &out)> get_gamepad_telemetry;
    std::function<std::vector<StorageRowView>(std::string &out_mode, std::string &out_cache_summary)> fetch_storage_info;
    std::function<bool(int folder_index, std::string &out_status)> open_storage_folder;
    std::function<bool(const std::string &cvar_name, std::string &out_status)> pick_storage_folder;
    std::function<bool(std::string &out_status)> clean_storage_caches;
    std::function<void()> request_server_refresh;

    /* Platform input & OSK environment */
    std::function<bool()> has_screen_keyboard;
    std::function<int()> get_last_input_device; /* 0=KBM, 1=Controller, 2=Touch */
    std::function<bool()> is_fullscreen_cursor_hidden;

    /* Retained in-game console callbacks */
    std::function<bool(ConsoleStateSnapshot &out)> con_get_state;
    std::function<int()> con_get_raw_line_count;
    std::function<bool(int index_from_oldest, ConsoleRawLine &out)> con_get_raw_line;
    std::function<std::vector<ConsoleRawLine>(int max_lines)> con_get_notify_lines;
    std::function<void(int max_lines, std::vector<ConsoleRawLine> &out)> con_fill_notify_lines;
    std::function<void(const std::string &text, int cursor_pos, int sel_anchor)> con_set_edit;
    std::function<void(int cursor_pos, int sel_anchor)> con_set_caret;
    std::function<void()> con_submit;
    std::function<void()> con_close;
    std::function<void(int dir)> con_history_step;
    std::function<void(int delta_lines)> con_scroll_by;
    std::function<void(float frac, int visible_rows)> con_scroll_to_frac;
    std::function<void(bool to_bottom)> con_scroll_to_edge;
    std::function<void()> con_clear_log;
    std::function<void(const std::string &text)> con_insert_text;
    std::function<void()> con_paste;
    std::function<std::vector<std::string>()> con_enum_commands;
    std::function<std::vector<ConsoleCvarEntry>()> con_enum_cvars;
    std::function<bool(const std::string &name, ConsoleCvarEntry &out)> con_find_cvar;
    std::function<std::vector<std::string>()> con_enum_aliases;
    std::function<std::vector<std::string>(const std::string &cmd_line, int cursor_offset, bool &strip_quotes)> con_enum_arg_completions;

    /* Optional rerelease online services callbacks (q1re, q2re) */
    std::function<bool(OnlineSnapshot &out)> online_get_snapshot;
    std::function<bool()> online_sign_in;
    std::function<void()> online_sign_out;
    std::function<bool(bool crossplay_only, bool hide_full, const std::string &search_text)> online_search_lobbies;
    std::function<std::vector<OnlineLobbyItem>()> online_fetch_lobbies;
    std::function<bool(int access, int max_players, bool allow_crossplay,
                       const std::string &server_name, const std::string &map_name,
                       const std::string &gametype)> online_create_lobby;
    std::function<bool(const std::string &lobby_id)> online_join_lobby_id;
    std::function<bool(const std::string &room_code)> online_join_lobby_code;
    std::function<bool()> online_leave_lobby;
    std::function<std::vector<OnlineMemberItem>()> online_fetch_lobby_members;
    std::function<bool(uint64_t peer_id)> online_kick_member;
    std::function<bool(const std::string &message, bool is_team)> online_send_chat;
    std::function<bool(bool transmitting)> online_set_voice_tx;
    std::function<bool(uint64_t peer_id, bool muted)> online_set_peer_muted;
    std::function<std::vector<OnlineFriendItem>()> online_fetch_friends;
    std::function<bool(uint64_t account_id)> online_invite_friend;
    std::function<bool(const std::string &dialog, uint64_t subject_id)> online_open_overlay;
    std::function<bool()> online_query_addons;
    std::function<std::vector<OnlineAddonItem>()> online_fetch_addons;
    std::function<bool(uint64_t addon_id)> online_download_addon;
};

bool IsSafeVirtualPath(const std::string &path);

class RmlRuntime {
public:
    explicit RmlRuntime(HostCallbacks host);
    ~RmlRuntime();

    RmlRuntime(const RmlRuntime &) = delete;
    RmlRuntime &operator=(const RmlRuntime &) = delete;

    bool Init(int width, int height, float dpi_scale);
    void Shutdown();
    bool IsInitialized() const;

    void Resize(int width, int height, float dpi_scale);
    bool OpenScreen(const std::string &screen_name);
    void CloseMenu();
    bool IsMenuOpen() const;
    bool IsOpaque() const;
    std::string ActiveScreen() const;

    /* Returns true if frame ran without error. Zero layout passes when idle. */
    void Tick(double now_sec);
    void RenderMenu();
    void RenderHud(const HudSnapshot &hud);

    /* Input routing (coordinates in physical pixels) */
    void OnMouseMove(int x, int y);
    void OnMouseButton(int button, bool down);
    void OnMouseWheel(float delta_y);
    bool OnKeyEvent(int rml_key, int modifiers, bool down, bool is_gamepad);
    void OnCharEvent(uint32_t codepoint);
    bool IsKeyBindCapturing() const;
    bool OnKeyBindCapture(int engine_key, bool down);

    /* Server browser live updates */
    void ClearServers();
    void AddOrUpdateServer(const ServerItem &item);
    void SetMapsForTest(std::vector<MapItem> maps);
    void SetDemosForTest(std::vector<DemoItem> demos);
    void SetSettingsFilter(const std::string &filter);
    void SetSettingsTab(int tab);
    void SetMultiplayerTab(int tab);
    void SetModsTab(int tab);
    void SetSettingsSubcatForTest(int tab, const std::string &subcat);
    void StartKeyBindCaptureForTest(const std::string &cmd, const std::string &label);
    std::string KeyBindPrimaryForTest(const std::string &cmd) const;
    void ScrollList(const std::string &which, int delta);
    void MarkDirty();
    void RefreshDisplays();
    void StepSettingForTest(const std::string &key, int dir);
    void TriggerActionForTest(const std::string &action);
    void StepPlayerForTest(const std::string &field, int dir);
    void HudEditorSelectWidgetForTest(const std::string &widget_key);
    void HudEditorSnapZoneForTest(const std::string &zone_key);
    void HudEditorToggleVisForTest();
    void HudEditorStepScaleForTest(int dir);
    void HudEditorApplyPresetForTest(const std::string &preset_id);
    void HudEditorStepGlobalForTest(const std::string &prop, int dir);
    void HudEditorRevertForTest();
    void HudEditorResetAllForTest();
    void ApplyDisplayTxForTest();
    void RevertDisplayTxForTest();
    std::vector<SettingRowView> SettingsRowsForTabForTest(int tab) const;
    std::string ActiveThemeFamilyForTest() const;
    std::string ActiveThemeTextureKeyForTest() const;
    std::string ActiveThemeRcssForTest() const;
    bool OnlineAnyLoadedForTest() const;
    bool OnlineInLobbyForTest() const;
    std::string OnlineRoomCodeForTest() const;
    int OnlineLobbiesCountForTest() const;
    int OnlineFriendsCountForTest() const;
    int OnlineAddonsCountForTest() const;
    void SetOnlineJoinCodeForTest(const std::string &code);
    void SetOnlineChatInputForTest(const std::string &msg);
    void StepHostForTest(const std::string &field, int dir);
    bool HasCapForTest(uint64_t cap_bit) const;
    int HudSlotCountForTest() const;
    std::string HudSlotLabelForTest(int idx) const;
    std::string HudSlotValueForTest(int idx) const;
    bool HasGameLogoForTest() const;
    std::string LogoWidthDpForTest() const;
    std::string LogoHeightDpForTest() const;
    bool HasPendingAnimationForTest() const;
    std::string PauseSessionLabelForTest() const;
    std::string StatusNoticeForTest() const;
    std::string SettingsFilterForTest() const;
    std::string MapsFilterForTest() const;
    std::string MapsModeFilterForTest() const;
    void SetMapsModeFilterForTest(const std::string &mode);
    int VisibleMapsCountForTest() const;

    /* Telemetry & diagnostics */
    const PerfStats &Stats() const;
    std::string FormatPerfJson() const;
    bool ScreenHasFallback(const std::string &screen) const;
    bool WantsTextInput() const;
    void SyncFromCvars();
    bool IsPlayerPreviewActive() const;
    RectPx PlayerPreviewRectPx() const;
    std::string SelectedPlayerModel() const;
    std::string SelectedPlayerSkin() const;

    /* Retained in-game console & on-screen keyboard */
    bool RenderConsole();
    bool IsConsoleActive() const;
    void OnConsoleOpenStateChanged(bool open);
    bool OnConsoleKeyEvent(int rml_key, int modifiers, bool down, GamepadButton pad_btn);
    bool OnConsoleMouseButton(int button, bool down);
    bool OnConsoleMouseWheel(float delta_y);
    void OnConsoleCharEvent(uint32_t codepoint);
    void OnConsoleMouseMove(int x, int y);
    void OnConsoleMouseLeave();
    bool OnConsoleEscape();
    void ConsolePointerTest(int x, int y, bool has_drag, int end_x, int end_y);
    std::string FormatConsoleReport() const;

    void RenderOsk();
    bool IsOskActive() const;
    bool IsOskServingConsole() const;
    bool OnOskGamepadKey(GamepadButton pad_btn, bool down);
    bool OnOskMouseButton(int button, bool down);
    bool OnOskMouseWheel(float delta_y);
    bool IsPointerOverOsk() const;
    std::string ExecOskCommand(const std::string &verb, int arg_index);
    uint32_t ConsoleLayoutPasses() const;
    uint32_t OskLayoutPasses() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fntech2::ui
