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

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float       pos[2];
    float       uv[2];
    uint32_t    rgba;
} rml_bridge_vertex_t;

typedef struct {
    int left;
    int top;
    int right;
    int bottom;
} rml_bridge_rect_t;

#define RML_HUD_MAX_SLOTS       5
#define RML_HUD_MAX_BADGES      6
#define RML_HUD_MAX_PARTY       3
#define RML_HUD_MAX_SIDEKICKS   2
#define RML_HUD_MAX_CHAT_LINES  12

typedef struct {
    const char  *timestamp;
    const char  *text;
    uint8_t     kind;   /* 0=chat, 1=team, 2=notify, 3=system */
    float       alpha;
} rml_bridge_hud_chat_line_t;

typedef struct {
    const char  *label;
    const char  *value_text;
    const char  *sub_text;
    int         value_int;
    float       bar_frac;
    const char  *tone;
} rml_bridge_hud_slot_t;

typedef struct {
    const char  *text;
    const char  *tone;
} rml_bridge_hud_badge_t;

typedef struct {
    const char  *name;
    int         level;
    int         hp;
    int         max_hp;
    int         nrg;
    int         max_nrg;
    bool        is_leader;
} rml_bridge_hud_party_t;

typedef struct {
    int         health;
    int         armor;
    int         ammo;
    int         slot_count;
    const char  *slot_labels[5];
    int         slot_values[5];
    int         fps;
    int         ping_ms;
    int         speed_ups;
    const char  *clock_label;
    const char  *map_label;
    const char  *now_playing;
    const char  *subtitle_line;
    const char  *subtitle_lines[4];
    int         subtitle_count;
    bool        show_hud;

    int                     slot_rich_count;
    rml_bridge_hud_slot_t   slots[RML_HUD_MAX_SLOTS];
    int                     split_left_count;

    const char  *stealth_label;
    float       stealth_frac;
    const char  *sidekick_lines[RML_HUD_MAX_SIDEKICKS];

    const char  *banner_line1;
    const char  *banner_line2;
    const char  *boss_name;
    float       boss_frac;
    const char  *boss_value_text;
    const char  *centerprint_text;
    float       centerprint_alpha;

    const char  *telem_fps;
    const char  *telem_speed;
    const char  *telem_timer;
    const char  *telem_kills;
    const char  *telem_net;
    const char  *telem_net_tone;
    const char  *top_right_extra;

    int                     badge_count;
    rml_bridge_hud_badge_t  badges[RML_HUD_MAX_BADGES];

    const char  *weapon_line;

    int                     party_count;
    rml_bridge_hud_party_t  party[RML_HUD_MAX_PARTY];
    const char  *interact_prompt;
    const char  *dialogue_speaker;
    const char  *dialogue_line1;
    const char  *dialogue_line2;

    rml_bridge_hud_chat_line_t chat_lines[RML_HUD_MAX_CHAT_LINES];
    int         chat_line_count;
    int         chat_scroll;
    int         chat_max_scroll;
    int         chat_total;
    bool        chat_input_open;
    bool        chat_input_team;
    const char  *chat_input_text;
    int         chat_input_cursor;
    bool        chat_show_timestamps;
    int         chat_width_mode;    /* 0=compact, 1=standard, 2=wide */
    int         chat_bg_mode;       /* 0=auto, 1=glass, 2=solid, 3=minimal */
    bool        hud_owns_chat;
    bool        hud_owns_notify;

    bool        hide_vitals;
    int         demo_bar_h_px;
    int         weapon_bar_right_px;
    int         weapon_bar_bottom_px;
    float       hud_alpha;
    float       safe_zone_frac;
} rml_bridge_hud_t;

typedef struct {
    bool        connected;
    int         connected_count;
    int         active_index;
    char        active_name[128];
    char        prompt_family[24];
    char        battery_label[32];
    bool        has_gyro;
    bool        has_accel;
    bool        has_trigger_rumble;
    bool        has_led;
    bool        gyro_active;
    bool        gyro_calibrating;
    bool        gyro_calibrated;
    float       gyro_cal_progress;
    float       gyro_stability_dps;
    float       gyro_yaw_dps;
    float       gyro_pitch_dps;
    float       left_x;
    float       left_y;
    float       right_x;
    float       right_y;
    float       left_trigger;
    float       right_trigger;
    float       deadzone_left;
    float       deadzone_right;
    float       outer_deadzone;
    uint32_t    buttons_mask;
    float       gyro_trace[16];
    uint32_t    handover_count;
    uint32_t    twin_echoes_ignored;
    bool        low_battery_warning;
    float       rumble_low;
    float       rumble_high;
    float       rumble_lt;
    float       rumble_rt;
    float       rumble_dampen;
} rml_bridge_gamepad_telemetry_t;

typedef struct {
    int         folder_index;
    char        label[48];
    char        path[256];
    char        size_label[64];
} rml_bridge_storage_row_t;

typedef struct {
    const char  *text;
    int         cursor_pos;
    int         sel_start;
    int         sel_end;
    bool        overstrike;
    bool        remote_mode;
    bool        open;
    float       current_height;
    float       dest_height;
    float       smooth_display;
    int         display_line;
    int         total_lines;
    uint32_t    log_generation;
    bool        has_download;
    int         download_percent;
    char        status_line[128];
    char        clock_str[32];
    char        version_str[64];
    bool        show_version;
    bool        no_print;
    bool        completion_popup;
    bool        command_prefix;
    int         private_start;
    bool        scroll_smooth;
    float       scroll_smooth_speed;
    int         scroll_lines;
    float       alpha;
} rml_bridge_console_state_t;

typedef struct {
    const char  *text;
    const char  *timestamp;
    uint8_t     color;
    uint32_t    seq;
    float       notify_alpha;
} rml_bridge_console_line_t;

typedef struct {
    const char  *name;
    const char  *value;
    const char  *default_value;
    uint32_t    flags;
    bool        modified;
    bool        is_private;
    bool        default_generator;
} rml_bridge_cvar_info_t;

typedef struct {
    bool        profile_supports;
    bool        platform_loaded;
    bool        platform_logged_on;
    bool        overlay_active;
    uint64_t    platform_caps;
    uint64_t    account_id;
    char        persona_name[128];
    char        platform_social_id[128];
    char        platform_provider[128];

    bool        service_loaded;
    bool        signed_in;
    bool        crossplay_enabled;
    bool        in_lobby;
    bool        is_lobby_host;
    bool        voice_transmitting;
    uint64_t    service_caps;
    char        display_name[128];
    char        platform_tag[32];
    char        social_id[128];
    char        service_provider[128];
    char        active_lobby_id[128];
    char        active_room_code[32];
    char        active_server_name[128];
    char        active_map[64];
    char        active_gametype[64];
    int         active_players;
    int         active_max_players;
    int         active_access;
} rml_bridge_online_snapshot_t;

typedef struct {
    char        lobby_id[128];
    char        room_code[32];
    char        server_name[128];
    char        host_name[128];
    char        map_name[64];
    char        gametype[64];
    char        mod_dir[64];
    int         current_players;
    int         max_players;
    bool        crossplay;
    bool        joinable;
    bool        has_password;
} rml_bridge_online_lobby_t;

typedef struct {
    uint64_t    peer_id;
    char        display_name[128];
    char        platform_tag[32];
    char        social_id[128];
    bool        is_host;
    bool        is_local;
    bool        is_muted;
    bool        is_speaking;
} rml_bridge_online_member_t;

typedef struct {
    uint64_t    account_id;
    char        persona_name[128];
    char        presence[256];
    char        connect_string[256];
    int         persona_state;
    bool        in_same_game;
} rml_bridge_online_friend_t;

typedef struct {
    uint64_t    addon_id;
    uint64_t    size_bytes;
    bool        installed;
    char        slug[64];
    char        title[128];
    char        version[32];
} rml_bridge_online_addon_t;

typedef struct {
    double      (*get_time_sec)(void);
    void        (*log)(int level, const char *msg);
    const char  *(*get_cvar)(const char *name, char *buf, size_t buf_size);
    void        (*set_cvar)(const char *name, const char *val);
    void        (*exec_cmd)(const char *cmd);
    const char  *(*get_profile_key)(void);
    const char  *(*get_profile_title)(void);
    const char  *(*get_renderer_name)(void);
    const char  *(*get_version_string)(void);
    const char  *(*get_active_game_dir)(void);
    const char  *(*get_base_game_dir)(void);
    bool        (*is_in_game)(void);
    const char  *(*get_current_map_label)(char *buf, size_t buf_size);
    bool        (*vulkan_compiled)(void);
    char        *(*get_clipboard)(void);
    void        (*free_clipboard)(char *ptr);
    void        (*set_clipboard)(const char *text);
    bool        (*load_vfs_file)(const char *vpath, uint8_t **out_data, size_t *out_len);
    void        (*free_vfs_file)(uint8_t *data);
    bool        (*load_vfs_file_async)(const char *vpath, uint8_t **out_data, size_t *out_len);
    void        (*free_vfs_file_async)(uint8_t *data);
    bool        (*vfs_file_exists)(const char *vpath);
    bool        (*extract_classic_conchars)(uint8_t **out_rgba, int *out_w, int *out_h);
    void        (*free_classic_conchars)(uint8_t *rgba);
    bool        (*run_preset_autodetect)(int *out_preset_id);
    void        (*on_close_menu)(void);
    void        (*on_switch_classic)(void);
    void        (*play_sound)(const char *sound);

    uint32_t    (*compile_geometry)(const rml_bridge_vertex_t *verts, uint32_t nverts,
                                    const uint32_t *indices, uint32_t nindices);
    void        (*render_geometry)(uint32_t geom, float tx, float ty,
                                   const float *transform_4x4, uint32_t texture,
                                   bool premul, const rml_bridge_rect_t *scissor);
    void        (*release_geometry)(uint32_t geom);
    uint32_t    (*create_texture)(const uint8_t *rgba, int w, int h);
    uint32_t    (*load_texture)(const char *source, int *out_w, int *out_h);
    void        (*release_texture)(uint32_t tex);
    bool        (*get_game_logo_size)(int *out_w, int *out_h);
    void        (*render_sdf_panel)(float x, float y, float w, float h,
                                    float radius, float border_width,
                                    uint32_t fill_rgba, uint32_t border_rgba, uint32_t glow_rgba,
                                    const rml_bridge_rect_t *scissor);
    uint32_t    (*push_layer)(const rml_bridge_rect_t *scissor);
    void        (*composite_layer)(uint32_t src_layer, uint32_t dst_layer,
                                   bool replace_blend, float opacity,
                                   const rml_bridge_rect_t *scissor);
    void        (*pop_layer)(void);
    bool        (*queue_async_work)(void (*fn)(void *ctx), void *ctx);

    void        (*enum_maps)(void (*sink)(const char *title, const char *bsp,
                                          const char *types, const char *levelshot, void *ctx), void *ctx);
    void        (*enum_episodes)(void (*sink)(const char *id, const char *name,
                                              const char *command, bool needs_skill, void *ctx), void *ctx);
    void        (*get_demo_status)(bool *out_recording, bool *out_playing, bool *out_paused);
    void        (*get_key_bindings)(const char *cmd, char *primary_out, size_t primary_sz,
                                    char *secondary_out, size_t secondary_sz);
    void        (*bind_key_num)(int engine_key, const char *cmd);
    void        (*unbind_cmd)(const char *cmd);
    const char  *(*keynum_to_name)(int engine_key);
    const char  *(*get_key_binding_cmd)(int engine_key);
    void        (*reset_default_binds)(void);
    void        (*enum_saves)(void (*sink)(const char *slot, const char *label, const char *comment,
                                           bool occupied, bool writable, bool deletable, void *ctx), void *ctx);
    void        (*enum_demos)(void (*sink)(const char *name, const char *ext, void *ctx), void *ctx);
    void        (*enum_mods)(void (*sink)(const char *title, const char *dir, void *ctx), void *ctx);
    void        (*enum_player_models)(void (*sink)(const char *model, void *ctx), void *ctx);
    void        (*enum_player_skins)(const char *model, void (*sink)(const char *skin, void *ctx), void *ctx);
    void        (*enum_audio_devices)(void (*sink)(const char *device_name, void *ctx), void *ctx);
    void        (*enum_hrtf_profiles)(void (*sink)(int index, const char *hrtf_name, void *ctx), void *ctx);
    void        (*enum_displays)(void (*sink)(int index, const char *label, void *ctx), void *ctx);
    bool        (*get_now_playing)(char *out_buf, size_t buf_size, bool *out_paused);
    void        (*enum_gamepads)(void (*sink)(int index, const char *name, void *ctx), void *ctx);
    bool        (*get_gamepad_telemetry)(rml_bridge_gamepad_telemetry_t *out);
    void        (*get_storage_info)(char *mode_out, size_t mode_sz,
                                    char *cache_summary_out, size_t cache_sz,
                                    void (*sink)(const rml_bridge_storage_row_t *row, void *ctx), void *ctx);
    bool        (*open_storage_folder)(int folder_index, char *status_out, size_t status_sz);
    bool        (*pick_storage_folder)(const char *cvar_name, char *status_out, size_t status_sz);
    bool        (*clean_storage_caches)(char *status_out, size_t status_sz);
    void        (*request_server_refresh)(void);

    /* Platform input & OSK environment */
    bool        (*has_screen_keyboard)(void);
    int         (*get_last_input_device)(void); /* 0=KBM, 1=Controller, 2=Touch */

    /* Retained in-game console bridge */
    void        (*con_get_state)(rml_bridge_console_state_t *out);
    int         (*con_get_raw_line_count)(void);
    bool        (*con_get_raw_line)(int index_from_oldest, rml_bridge_console_line_t *out);
    int         (*con_get_notify_lines)(rml_bridge_console_line_t *out, int max_lines);
    void        (*con_set_edit)(const char *text, int cursor_pos, int sel_anchor);
    void        (*con_set_caret)(int cursor_pos, int sel_anchor);
    void        (*con_submit)(void);
    void        (*con_close)(void);
    void        (*con_history_step)(int dir);
    void        (*con_scroll_by)(int delta_lines);
    void        (*con_scroll_to_frac)(float frac, int visible_rows);
    void        (*con_scroll_to_edge)(bool to_bottom);
    void        (*con_clear_log)(void);
    void        (*con_insert_text)(const char *text);
    void        (*con_paste)(void);
    void        (*con_enum_commands)(void (*sink)(const char *name, void *ctx), void *ctx);
    void        (*con_enum_cvars)(void (*sink)(const rml_bridge_cvar_info_t *info, void *ctx), void *ctx);
    bool        (*con_find_cvar)(const char *name, rml_bridge_cvar_info_t *out);
    void        (*con_enum_aliases)(void (*sink)(const char *name, void *ctx), void *ctx);
    void        (*con_enum_arg_completions)(const char *cmd_line, int cursor_offset, bool *strip_quotes,
                                            void (*sink)(const char *match, void *ctx), void *ctx);

    /* Optional rerelease online services bridge (q1re, q2re only; quiet when absent) */
    bool        (*online_get_snapshot)(rml_bridge_online_snapshot_t *out);
    bool        (*online_sign_in)(void);
    void        (*online_sign_out)(void);
    bool        (*online_search_lobbies)(bool crossplay_only, bool hide_full, const char *search_text);
    void        (*online_enum_lobbies)(void (*sink)(const rml_bridge_online_lobby_t *item, void *ctx), void *ctx);
    bool        (*online_create_lobby)(int access, int max_players, bool allow_crossplay,
                                       const char *server_name, const char *map_name, const char *gametype);
    bool        (*online_join_lobby_id)(const char *lobby_id);
    bool        (*online_join_lobby_code)(const char *room_code);
    bool        (*online_leave_lobby)(void);
    void        (*online_enum_lobby_members)(void (*sink)(const rml_bridge_online_member_t *item, void *ctx), void *ctx);
    bool        (*online_kick_member)(uint64_t peer_id);
    bool        (*online_send_chat)(const char *message, bool is_team);
    bool        (*online_set_voice_tx)(bool transmitting);
    bool        (*online_set_peer_muted)(uint64_t peer_id, bool muted);
    void        (*online_enum_friends)(void (*sink)(const rml_bridge_online_friend_t *item, void *ctx), void *ctx);
    bool        (*online_invite_friend)(uint64_t account_id);
    bool        (*online_open_overlay)(const char *dialog, uint64_t subject_id);
    bool        (*online_query_addons)(void);
    void        (*online_enum_addons)(void (*sink)(const rml_bridge_online_addon_t *item, void *ctx), void *ctx);
    bool        (*online_download_addon)(uint64_t addon_id);
} rml_bridge_host_t;

void    *RmlBridge_Create(const rml_bridge_host_t *host, int width, int height, float dpi_scale);
void    RmlBridge_Destroy(void *handle);
void    RmlBridge_Resize(void *handle, int width, int height, float dpi_scale);
bool    RmlBridge_OpenScreen(void *handle, const char *screen);
void    RmlBridge_SetSettingsTab(void *handle, int tab);
void    RmlBridge_SetMultiplayerTab(void *handle, int tab);
void    RmlBridge_SetModsTab(void *handle, int tab);
void    RmlBridge_CloseMenu(void *handle);
bool    RmlBridge_IsMenuOpen(void *handle);
bool    RmlBridge_IsOpaque(void *handle);
void    RmlBridge_Tick(void *handle, double now_sec);
void    RmlBridge_RenderMenu(void *handle);
void    RmlBridge_RenderHud(void *handle, const rml_bridge_hud_t *hud);
void    RmlBridge_OnMouseMove(void *handle, int x, int y);
void    RmlBridge_OnMouseButton(void *handle, int button, bool down);
void    RmlBridge_OnMouseWheel(void *handle, float delta_y);
bool    RmlBridge_OnEngineKey(void *handle, int engine_key, bool shift, bool ctrl, bool alt, bool down);
void    RmlBridge_OnChar(void *handle, uint32_t codepoint);
void    RmlBridge_ClearServers(void *handle);
void    RmlBridge_AddOrUpdateServer(void *handle, const char *name, const char *map,
                                    const char *players, const char *address,
                                    int num_players, int max_players, int ping);
void    RmlBridge_AddOrUpdateServerEx(void *handle, const char *name, const char *mod,
                                      const char *map, const char *players, const char *address,
                                      int num_players, int max_players, int ping,
                                      int needpass, int anticheat, bool profile_compat,
                                      const char *ruleset, const char *roster,
                                      const char *rules_summary);
void    RmlBridge_SyncFromCvars(void *handle);
void    RmlBridge_RefreshDisplays(void *handle);
bool    RmlBridge_IsPlayerPreviewActive(void *handle, rml_bridge_rect_t *out_rect,
                                        char *out_model, size_t model_sz,
                                        char *out_skin, size_t skin_sz);
size_t  RmlBridge_FormatPerfJson(void *handle, char *buf, size_t buf_size);

/* Retained in-game console & on-screen keyboard */
bool    RmlBridge_RenderConsole(void *handle);
bool    RmlBridge_IsConsoleActive(void *handle);
void    RmlBridge_ConsoleOnOpenStateChanged(void *handle, bool open);
bool    RmlBridge_ConsoleKeyEvent(void *handle, int engine_key, bool shift, bool ctrl, bool alt, bool down);
void    RmlBridge_ConsoleCharEvent(void *handle, uint32_t codepoint);
void    RmlBridge_ConsoleMouseMove(void *handle, int x, int y);
void    RmlBridge_ConsoleMouseLeave(void *handle);
bool    RmlBridge_ConsoleHandleEscape(void *handle);
void    RmlBridge_ConsolePointerTest(void *handle, int x, int y, bool has_drag, int end_x, int end_y);
size_t  RmlBridge_FormatConsoleReport(void *handle, char *buf, size_t buf_size);

void    RmlBridge_RenderOsk(void *handle);
bool    RmlBridge_RenderPointer(void *handle, bool in_window);
bool    RmlBridge_IsOskActive(void *handle);
bool    RmlBridge_IsOskServingConsole(void *handle);
bool    RmlBridge_OskKeyEvent(void *handle, int engine_key, bool shift, bool ctrl, bool alt, bool down);
size_t  RmlBridge_OskCommand(void *handle, const char *verb, int arg_index, char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif
