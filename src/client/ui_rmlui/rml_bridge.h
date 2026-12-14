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

typedef struct {
    int         health;
    int         armor;
    int         ammo;
    int         fps;
    const char  *map_label;
    const char  *now_playing;
    const char  *subtitle_line;
    bool        show_hud;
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
    float       rumble_low;
    float       rumble_high;
    float       rumble_lt;
    float       rumble_rt;
    float       rumble_dampen;
} rml_bridge_gamepad_telemetry_t;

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
    bool        (*is_in_game)(void);
    bool        (*vulkan_compiled)(void);
    char        *(*get_clipboard)(void);
    void        (*free_clipboard)(char *ptr);
    void        (*set_clipboard)(const char *text);
    bool        (*load_vfs_file)(const char *vpath, uint8_t **out_data, size_t *out_len);
    void        (*free_vfs_file)(uint8_t *data);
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

    void        (*enum_maps)(void (*sink)(const char *title, const char *bsp,
                                          const char *types, const char *levelshot, void *ctx), void *ctx);
    void        (*enum_saves)(void (*sink)(const char *slot, const char *label, const char *comment,
                                           bool occupied, bool writable, bool deletable, void *ctx), void *ctx);
    void        (*enum_demos)(void (*sink)(const char *name, const char *ext, void *ctx), void *ctx);
    void        (*enum_mods)(void (*sink)(const char *title, const char *dir, void *ctx), void *ctx);
    void        (*enum_player_models)(void (*sink)(const char *model, void *ctx), void *ctx);
    void        (*enum_player_skins)(const char *model, void (*sink)(const char *skin, void *ctx), void *ctx);
    void        (*enum_audio_devices)(void (*sink)(const char *device_name, void *ctx), void *ctx);
    void        (*enum_displays)(void (*sink)(int index, const char *label, void *ctx), void *ctx);
    bool        (*get_now_playing)(char *out_buf, size_t buf_size, bool *out_paused);
    void        (*enum_gamepads)(void (*sink)(int index, const char *name, void *ctx), void *ctx);
    bool        (*get_gamepad_telemetry)(rml_bridge_gamepad_telemetry_t *out);
    void        (*request_server_refresh)(void);
} rml_bridge_host_t;

void    *RmlBridge_Create(const rml_bridge_host_t *host, int width, int height, float dpi_scale);
void    RmlBridge_Destroy(void *handle);
void    RmlBridge_Resize(void *handle, int width, int height, float dpi_scale);
bool    RmlBridge_OpenScreen(void *handle, const char *screen);
void    RmlBridge_SetSettingsTab(void *handle, int tab);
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
void    RmlBridge_SyncFromCvars(void *handle);
bool    RmlBridge_IsPlayerPreviewActive(void *handle, rml_bridge_rect_t *out_rect,
                                        char *out_model, size_t model_sz,
                                        char *out_skin, size_t skin_sz);
size_t  RmlBridge_FormatPerfJson(void *handle, char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif
