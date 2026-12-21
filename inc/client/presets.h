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

typedef enum {
    PRESET_INVALID = -1,
    PRESET_VANILLA = 0,
    PRESET_RETRO_CRT,
    PRESET_SOFTWARE,
    PRESET_VERITE,
    PRESET_MYSTIQUE,
    PRESET_POWERVR,
    PRESET_VOODOO2,
    PRESET_PSX,
    PRESET_N64,
    PRESET_LOW_POWER,
    PRESET_COMPETITIVE,
    PRESET_BALANCED,
    PRESET_QUALITY,
    PRESET_ULTRA,
    PRESET_COUNT
} experience_preset_t;

typedef struct {
    const char *cvar_name;
    const char *value;
} preset_cvar_entry_t;

typedef struct {
    experience_preset_t id;
    const char *key;
    const char *label;
    const char *description;
    const preset_cvar_entry_t *entries;
    size_t entry_count;
} preset_desc_t;

typedef struct {
    bool observation_valid;
    bool renderer_is_vulkan;
    bool is_discrete_gpu;
    bool is_integrated_gpu;
    bool is_software_or_unknown;
    bool is_handheld_or_battery;
    bool has_compute_shaders;
    bool has_shadowmaps;
    uint32_t dedicated_vram_mib;
    int drawable_width;
    int drawable_height;
} preset_hw_caps_t;

typedef enum {
    SETTINGS_DEP_ALWAYS = 0,
    SETTINGS_DEP_SHADOWMAPS,
    SETTINGS_DEP_BLOOM,
    SETTINGS_DEP_OPENAL,
    SETTINGS_DEP_GAMEPAD,
    SETTINGS_DEP_MODERN_HUD,
    SETTINGS_DEP_VULKAN_COMPILED,
    SETTINGS_DEP_RES_SCALE_ENABLED,
    SETTINGS_DEP_WINDOWED,
    SETTINGS_DEP_EXCLUSIVE_FULLSCREEN,
    SETTINGS_DEP_RESOLUTION_SELECTABLE,
    SETTINGS_DEP_MOTION_BLUR,
    SETTINGS_DEP_DIALOGUE_DUCKING,
    SETTINGS_DEP_CLASSIC_HUD,
    SETTINGS_DEP_CLASSIC_CROSSHAIR,
    SETTINGS_DEP_VECTOR_CROSSHAIR,
    SETTINGS_DEP_WEAPON_BAR,
    SETTINGS_DEP_CHATHUD,
    SETTINGS_DEP_RETAINED_CHAT,
} settings_dep_kind_t;

#define SETTINGS_TX_MAX_ENTRIES   48
#define SETTINGS_TX_KEY_MAX       64
#define SETTINGS_TX_VAL_MAX       128
#define SETTINGS_REVERT_TIMEOUT_MS 15000ULL

typedef struct {
    char cvar_name[SETTINGS_TX_KEY_MAX];
    char old_value[SETTINGS_TX_VAL_MAX];
    char new_value[SETTINGS_TX_VAL_MAX];
    bool requires_vid_restart;
    bool requires_snd_restart;
} settings_tx_entry_t;

typedef struct {
    bool active;
    bool awaiting_confirm;
    uint64_t applied_time_ms;
    uint64_t timeout_ms;
    size_t count;
    settings_tx_entry_t entries[SETTINGS_TX_MAX_ENTRIES];
} settings_tx_t;

/* Cvar/command hooks allow unit tests to run without full engine startup. */
typedef struct {
    const char *(*get_cvar)(const char *name, void *user);
    void (*set_cvar)(const char *name, const char *value, void *user);
    void (*exec_cmd)(const char *cmd, void *user);
    const char *(*get_profile_key)(void *user);
    bool (*vulkan_compiled)(void *user);
    void *user;
} presets_host_t;

const preset_desc_t *Presets_GetDesc(experience_preset_t id);
experience_preset_t Presets_FindByKey(const char *key);
const char *Presets_ExpectedValueForProfile(experience_preset_t id,
                                            const char *profile_key,
                                            const char *cvar_name);

experience_preset_t Presets_AutoDetect(const preset_hw_caps_t *caps);

bool Presets_ApplyWithHost(experience_preset_t id, const presets_host_t *host);
bool Presets_IsRowModifiedWithHost(experience_preset_t base_id,
                                   const char *cvar_name,
                                   const presets_host_t *host);
bool Presets_ResetRowWithHost(experience_preset_t base_id,
                              const char *cvar_name,
                              const presets_host_t *host);
bool Presets_AnyRowModifiedWithHost(experience_preset_t base_id,
                                    const presets_host_t *host);

bool Settings_EvaluateDependencyWithHost(settings_dep_kind_t dep,
                                         const presets_host_t *host,
                                         const char **out_reason);

void SettingsTx_Init(settings_tx_t *tx);
bool SettingsTx_Stage(settings_tx_t *tx,
                      const char *cvar_name,
                      const char *new_value,
                      bool requires_vid_restart,
                      bool requires_snd_restart,
                      const presets_host_t *host);
bool SettingsTx_Apply(settings_tx_t *tx,
                      uint64_t now_ms,
                      const presets_host_t *host);
bool SettingsTx_Tick(settings_tx_t *tx,
                     uint64_t now_ms,
                     const presets_host_t *host);
void SettingsTx_Confirm(settings_tx_t *tx);
bool SettingsTx_Revert(settings_tx_t *tx, const presets_host_t *host);
uint32_t SettingsTx_RemainingSeconds(const settings_tx_t *tx, uint64_t now_ms);

#ifndef FNTECH2_PRESETS_TEST_ONLY
void Presets_Init(void);
void Presets_Shutdown(void);
void Presets_Frame(uint64_t now_ms);

experience_preset_t Presets_GetSelected(void);
bool Presets_Apply(experience_preset_t id);
bool Presets_IsRowModified(const char *cvar_name);
bool Presets_ResetRow(const char *cvar_name);
bool Presets_IsCustom(void);
bool Presets_RunAutoDetect(experience_preset_t *out_preset);
bool Settings_IsRowEnabled(settings_dep_kind_t dep, const char **out_reason);

settings_tx_t *Presets_GetDisplayTx(void);
bool Presets_StageDisplayChange(const char *cvar_name, const char *new_value,
                                bool requires_vid_restart, bool requires_snd_restart);
bool Presets_ApplyDisplayChanges(void);
void Presets_ConfirmDisplayChanges(void);
bool Presets_RevertDisplayChanges(void);
#endif

#ifdef __cplusplus
}
#endif
