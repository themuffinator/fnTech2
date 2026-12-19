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

/* Fallback constants matching OpenAL Soft <AL/alext.h> so this helper stays
 * self-contained and unit-testable without requiring OpenAL headers. */
#define QAL_ALC_FALSE                       0
#define QAL_ALC_TRUE                        1
#define QAL_ALC_DONT_CARE_SOFT              0x0002
#define QAL_ALC_HRTF_SOFT                   0x1992
#define QAL_ALC_HRTF_ID_SOFT                0x1996
#define QAL_ALC_HRTF_DISABLED_SOFT          0x0000
#define QAL_ALC_HRTF_ENABLED_SOFT           0x0001
#define QAL_ALC_HRTF_DENIED_SOFT            0x0002
#define QAL_ALC_HRTF_REQUIRED_SOFT          0x0003
#define QAL_ALC_HRTF_HEADPHONES_DETECTED    0x0004
#define QAL_ALC_HRTF_UNSUPPORTED_FORMAT     0x0005

/* ALC_SOFT_output_mode constants */
#define QAL_ALC_OUTPUT_MODE_SOFT            0x19AC
#define QAL_ALC_ANY_SOFT                    0x19AD
#define QAL_ALC_MONO_SOFT                   0x1500
#define QAL_ALC_STEREO_SOFT                 0x1501
#define QAL_ALC_STEREO_BASIC_SOFT           0x19AE
#define QAL_ALC_STEREO_UHJ_SOFT             0x19AF
#define QAL_ALC_STEREO_HRTF_SOFT            0x19B2
#define QAL_ALC_QUAD_SOFT                   0x1503
#define QAL_ALC_SURROUND_5_1_SOFT           0x1504
#define QAL_ALC_SURROUND_6_1_SOFT           0x1505
#define QAL_ALC_SURROUND_7_1_SOFT           0x1506

/* ALC_SOFT_output_limiter constant */
#define QAL_ALC_OUTPUT_LIMITER_SOFT         0x199A

typedef enum {
    QAL_OUT_AUTO = 0,
    QAL_OUT_HEADPHONES,
    QAL_OUT_SPEAKERS,
    QAL_OUT_QUAD,
    QAL_OUT_5POINT1,
    QAL_OUT_6POINT1,
    QAL_OUT_7POINT1,
} qal_output_mode_t;

#define QAL_HOTPLUG_POLL_INTERVAL_MS        250ULL
#define QAL_HOTPLUG_RETRY_BACKOFF_MS        1000ULL

/* Atomic event bitflags set by ALC_SOFT_system_events callback or UI/cvar changes. */
enum {
    QAL_EV_NONE             = 0u,
    QAL_EV_DEFAULT_CHANGED  = (1u << 0),
    QAL_EV_DEVICE_ADDED     = (1u << 1),
    QAL_EV_DEVICE_REMOVED   = (1u << 2),
    QAL_EV_USER_REOPEN      = (1u << 3),
    QAL_EV_USER_RESET_HRTF  = (1u << 4),
};

typedef enum {
    QAL_ACTION_NONE = 0,
    QAL_ACTION_REOPEN_DEFAULT,
    QAL_ACTION_REOPEN_CONFIGURED,
    QAL_ACTION_RESET_DEVICE,
    QAL_ACTION_NEED_RESTART,
} qal_hotplug_action_t;

typedef struct {
    bool        fallback_to_default;
    bool        disconnected;
    uint64_t    next_retry_ms;
    uint64_t    last_poll_ms;
} qal_hotplug_state_t;

typedef struct {
    uint32_t    events;
    bool        device_connected;
    bool        has_reopen_ext;
    bool        has_reset_ext;
    const char  *configured_device;
    const char  *available_devices; /* double-NUL-terminated ALC specifier list */
    uint64_t    now_ms;
} qal_hotplug_input_t;

size_t QAL_ParseDeviceList(const char *double_nul_list, const char **out_names, size_t max_names);
bool QAL_DeviceListContains(const char *double_nul_list, const char *target_name);
void QAL_FormatDeviceDisplayName(const char *raw_name, char *out_buf, size_t out_size, size_t max_chars);

size_t QAL_BuildHrtfAttribs(int hrtf_mode, bool has_hrtf_ext, int *out_attribs, size_t max_attribs);
size_t QAL_BuildDeviceAttribs(int hrtf_mode, bool has_hrtf_ext, int hrtf_index,
                              qal_output_mode_t out_mode, bool has_output_mode_ext,
                              int *out_attribs, size_t max_attribs);
size_t QAL_BuildDeviceAttribsEx(int hrtf_mode, bool has_hrtf_ext, int hrtf_index,
                                qal_output_mode_t out_mode, bool has_output_mode_ext,
                                bool output_limiter_enabled, bool has_output_limiter_ext,
                                int *out_attribs, size_t max_attribs);
const char *QAL_HrtfStatusToString(int status);
qal_output_mode_t QAL_ParseOutputMode(const char *str);
const char *QAL_OutputModeToString(qal_output_mode_t mode);
const char *QAL_OutputModeAlcEnumToString(int alc_mode);
int QAL_ResolveHrtfSpecifierIndex(const char *hrtf_id_str,
                                  const char *const *names,
                                  int count);

void QAL_HotplugInitState(qal_hotplug_state_t *state);
qal_hotplug_action_t QAL_EvaluateHotplug(qal_hotplug_state_t *state, const qal_hotplug_input_t *in);
void QAL_NoteReopenResult(qal_hotplug_state_t *state, qal_hotplug_action_t action,
                          bool succeeded, bool configured_is_set, uint64_t now_ms);

void S_ComputeBModelSoundOrigin(const float ent_origin[3],
                                const float model_mins[3],
                                const float model_maxs[3],
                                const float listener_pos[3],
                                bool nearest_point,
                                float out_origin[3]);

void S_FormatMusicDisplayTitle(const char *tag_artist,
                               const char *tag_title,
                               const char *raw_path_or_name,
                               char *out_buf,
                               size_t out_size);

float S_ComputeToastAlpha(int mode, uint64_t now_ms, uint64_t start_ms, uint64_t duration_ms);

/* OpenAL Soft AL_SOFT_source_resampler selection & DMA mixer resampling (#93). */
int QAL_ResolveResamplerIndex(const char *mode_str,
                              const char *const *names,
                              int count,
                              int default_idx);

void DMA_ResamplePCM(const void *src, int src_samples,
                     int width, int channels,
                     void *dst, int out_samples,
                     int64_t fracstep, bool linear_interp);

/* Focus-loss audio silencing policy (s_auto_focus / s_muteWhenUnfocused).
 * Focus levels match client active_t: 0 = minimized, 1 = visible/unfocused, 2 = focused. */
int S_ClampFocusLevel(int auto_focus);
bool S_ShouldAudioBeActive(int window_active_level, int auto_focus_level);
int S_FocusLevelFromMuteUnfocused(bool mute_when_unfocused, int current_auto_focus);
bool S_MuteUnfocusedFromFocusLevel(int auto_focus_level);
const char *S_FocusPolicyToString(int auto_focus_level);

#ifdef __cplusplus
}
#endif
