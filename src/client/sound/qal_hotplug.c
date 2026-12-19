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

#include "qal_hotplug.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int qal_stricmp(const char *a, const char *b)
{
    if (!a) a = "";
    if (!b) b = "";
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb)
            return ca - cb;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int qal_strnicmp(const char *a, const char *b, size_t n)
{
    if (!a) a = "";
    if (!b) b = "";
    for (size_t i = 0; i < n; i++) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb)
            return ca - cb;
        if (!ca)
            return 0;
    }
    return 0;
}

static void qal_copy_sanitized(const char *src, char *dst, size_t dst_size)
{
    if (!dst || dst_size == 0)
        return;
    if (!src) {
        dst[0] = '\0';
        return;
    }

    size_t out = 0;
    for (const char *p = src; *p && out + 1 < dst_size; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == 0x7f)
            continue;
        dst[out++] = (char)c;
    }
    dst[out] = '\0';

    /* Trim leading/trailing spaces */
    size_t start = 0;
    while (dst[start] == ' ')
        start++;
    if (start > 0) {
        memmove(dst, dst + start, out - start + 1);
        out -= start;
    }
    while (out > 0 && dst[out - 1] == ' ')
        dst[--out] = '\0';
}

size_t QAL_ParseDeviceList(const char *double_nul_list, const char **out_names, size_t max_names)
{
    if (!double_nul_list || !*double_nul_list)
        return 0;

    size_t count = 0;
    const char *p = double_nul_list;
    while (*p) {
        size_t len = strlen(p);
        if (len > 0) {
            bool duplicate = false;
            if (out_names) {
                for (size_t i = 0; i < count; i++) {
                    if (strcmp(out_names[i], p) == 0) {
                        duplicate = true;
                        break;
                    }
                }
            }
            if (!duplicate) {
                if (out_names && count < max_names) {
                    out_names[count] = p;
                }
                count++;
                if (out_names && count >= max_names)
                    break;
            }
        }
        p += len + 1;
    }
    return count;
}

bool QAL_DeviceListContains(const char *double_nul_list, const char *target_name)
{
    if (!double_nul_list || !*double_nul_list || !target_name || !*target_name)
        return false;

    const char *p = double_nul_list;
    while (*p) {
        size_t len = strlen(p);
        if (strcmp(p, target_name) == 0)
            return true;
        p += len + 1;
    }
    return false;
}

void QAL_FormatDeviceDisplayName(const char *raw_name, char *out_buf, size_t out_size, size_t max_chars)
{
    if (!out_buf || out_size == 0)
        return;

    if (!raw_name || !*raw_name) {
        snprintf(out_buf, out_size, "System Default");
        return;
    }

    /* Strip verbose OpenAL Soft backend prefix so hardware names fit comfortably. */
    static const char prefix[] = "OpenAL Soft on ";
    const char *trimmed = raw_name;
    if (qal_strnicmp(trimmed, prefix, sizeof(prefix) - 1) == 0 && trimmed[sizeof(prefix) - 1]) {
        trimmed += sizeof(prefix) - 1;
    }

    char clean[256];
    qal_copy_sanitized(trimmed, clean, sizeof(clean));
    if (!clean[0]) {
        snprintf(out_buf, out_size, "System Default");
        return;
    }

    size_t limit = out_size - 1;
    if (max_chars > 0 && max_chars < limit)
        limit = max_chars;

    size_t len = strlen(clean);
    if (len <= limit) {
        memcpy(out_buf, clean, len + 1);
        return;
    }

    if (limit <= 3) {
        memcpy(out_buf, clean, limit);
        out_buf[limit] = '\0';
        return;
    }

    memcpy(out_buf, clean, limit - 3);
    out_buf[limit - 3] = '.';
    out_buf[limit - 2] = '.';
    out_buf[limit - 1] = '.';
    out_buf[limit] = '\0';
}

size_t QAL_BuildHrtfAttribs(int hrtf_mode, bool has_hrtf_ext, int *out_attribs, size_t max_attribs)
{
    if (!out_attribs || max_attribs == 0)
        return 0;

    if (!has_hrtf_ext || max_attribs < 3) {
        out_attribs[0] = 0;
        return 0;
    }

    int hrtf_val = QAL_ALC_FALSE;
    if (hrtf_mode == 1)
        hrtf_val = QAL_ALC_DONT_CARE_SOFT;
    else if (hrtf_mode >= 2)
        hrtf_val = QAL_ALC_TRUE;

    out_attribs[0] = QAL_ALC_HRTF_SOFT;
    out_attribs[1] = hrtf_val;
    out_attribs[2] = 0;
    return 2;
}

const char *QAL_HrtfStatusToString(int status)
{
    switch (status) {
    case QAL_ALC_HRTF_DISABLED_SOFT:       return "disabled";
    case QAL_ALC_HRTF_ENABLED_SOFT:        return "enabled";
    case QAL_ALC_HRTF_DENIED_SOFT:         return "denied";
    case QAL_ALC_HRTF_REQUIRED_SOFT:       return "required";
    case QAL_ALC_HRTF_HEADPHONES_DETECTED: return "enabled (headphones detected)";
    case QAL_ALC_HRTF_UNSUPPORTED_FORMAT:  return "unsupported format";
    default:                               return "unknown";
    }
}

qal_output_mode_t QAL_ParseOutputMode(const char *str)
{
    if (!str || !*str)
        return QAL_OUT_AUTO;
    if (qal_stricmp(str, "headphones") == 0 || qal_stricmp(str, "headphone") == 0)
        return QAL_OUT_HEADPHONES;
    if (qal_stricmp(str, "speakers") == 0 || qal_stricmp(str, "stereo") == 0)
        return QAL_OUT_SPEAKERS;
    if (qal_stricmp(str, "quad") == 0 || qal_stricmp(str, "4.0") == 0)
        return QAL_OUT_QUAD;
    if (qal_stricmp(str, "5.1") == 0 || qal_stricmp(str, "surround") == 0 ||
        qal_stricmp(str, "surround51") == 0)
        return QAL_OUT_5POINT1;
    if (qal_stricmp(str, "6.1") == 0 || qal_stricmp(str, "surround61") == 0)
        return QAL_OUT_6POINT1;
    if (qal_stricmp(str, "7.1") == 0 || qal_stricmp(str, "surround71") == 0)
        return QAL_OUT_7POINT1;
    return QAL_OUT_AUTO;
}

const char *QAL_OutputModeToString(qal_output_mode_t mode)
{
    switch (mode) {
    case QAL_OUT_HEADPHONES: return "headphones";
    case QAL_OUT_SPEAKERS:   return "speakers";
    case QAL_OUT_QUAD:       return "quad";
    case QAL_OUT_5POINT1:    return "5.1";
    case QAL_OUT_6POINT1:    return "6.1";
    case QAL_OUT_7POINT1:    return "7.1";
    case QAL_OUT_AUTO:
    default:                 return "auto";
    }
}

const char *QAL_OutputModeAlcEnumToString(int alc_mode)
{
    switch (alc_mode) {
    case QAL_ALC_MONO_SOFT:         return "mono";
    case QAL_ALC_STEREO_SOFT:       return "stereo";
    case QAL_ALC_STEREO_BASIC_SOFT: return "speakers (stereo basic)";
    case QAL_ALC_STEREO_UHJ_SOFT:   return "stereo UHJ";
    case QAL_ALC_STEREO_HRTF_SOFT:  return "headphones (HRTF)";
    case QAL_ALC_QUAD_SOFT:         return "quad";
    case QAL_ALC_SURROUND_5_1_SOFT: return "5.1 surround";
    case QAL_ALC_SURROUND_6_1_SOFT: return "6.1 surround";
    case QAL_ALC_SURROUND_7_1_SOFT: return "7.1 surround";
    case QAL_ALC_ANY_SOFT:          return "auto";
    default:                        return "unknown";
    }
}

int QAL_ResolveHrtfSpecifierIndex(const char *hrtf_id_str,
                                  const char *const *names,
                                  int count)
{
    if (!hrtf_id_str || !*hrtf_id_str || count <= 0)
        return -1;
    if (qal_stricmp(hrtf_id_str, "default") == 0 ||
        qal_stricmp(hrtf_id_str, "auto") == 0)
        return -1;

    bool all_digits = true;
    for (const char *p = hrtf_id_str; *p; p++) {
        if (!isdigit((unsigned char)*p)) {
            all_digits = false;
            break;
        }
    }
    if (all_digits) {
        int idx = atoi(hrtf_id_str);
        return (idx >= 0 && idx < count) ? idx : -1;
    }

    if (!names)
        return -1;

    /* Pass 1: exact case-insensitive match */
    for (int i = 0; i < count; i++) {
        if (names[i] && qal_stricmp(names[i], hrtf_id_str) == 0)
            return i;
    }

    /* Pass 2: case-insensitive substring match */
    size_t nlen = strlen(hrtf_id_str);
    for (int i = 0; i < count; i++) {
        if (!names[i])
            continue;
        for (const char *p = names[i]; *p; p++) {
            if (qal_strnicmp(p, hrtf_id_str, nlen) == 0)
                return i;
        }
    }
    return -1;
}

size_t QAL_BuildDeviceAttribsEx(int hrtf_mode, bool has_hrtf_ext, int hrtf_index,
                                qal_output_mode_t out_mode, bool has_output_mode_ext,
                                bool output_limiter_enabled, bool has_output_limiter_ext,
                                int *out_attribs, size_t max_attribs)
{
    if (!out_attribs || max_attribs == 0)
        return 0;

    size_t n = 0;
    int effective_hrtf = hrtf_mode;
    if (out_mode == QAL_OUT_HEADPHONES && effective_hrtf >= 1) {
        /* Explicit headphones output mode activates HRTF whenever al_hrtf is Auto (1) or Force (2). */
        effective_hrtf = 2;
    } else if (out_mode == QAL_OUT_SPEAKERS && effective_hrtf == 1) {
        /* Explicit desktop speakers mode disables Auto HRTF cleanly. */
        effective_hrtf = 0;
    } else if (out_mode == QAL_OUT_QUAD || out_mode == QAL_OUT_5POINT1 ||
               out_mode == QAL_OUT_6POINT1 || out_mode == QAL_OUT_7POINT1) {
        /* Multi-channel surround layouts disable stereo-only HRTF cleanly. */
        effective_hrtf = 0;
    }

    if (has_hrtf_ext && n + 3 <= max_attribs) {
        int hrtf_val = QAL_ALC_FALSE;
        if (effective_hrtf == 1)
            hrtf_val = QAL_ALC_DONT_CARE_SOFT;
        else if (effective_hrtf >= 2)
            hrtf_val = QAL_ALC_TRUE;

        out_attribs[n++] = QAL_ALC_HRTF_SOFT;
        out_attribs[n++] = hrtf_val;

        if (hrtf_index >= 0 && effective_hrtf > 0 && n + 3 <= max_attribs) {
            out_attribs[n++] = QAL_ALC_HRTF_ID_SOFT;
            out_attribs[n++] = hrtf_index;
        }
    }

    if (has_output_mode_ext && out_mode != QAL_OUT_AUTO && n + 3 <= max_attribs) {
        int alc_mode = QAL_ALC_ANY_SOFT;
        switch (out_mode) {
        case QAL_OUT_HEADPHONES:
            alc_mode = (effective_hrtf >= 2 && has_hrtf_ext)
                ? QAL_ALC_STEREO_HRTF_SOFT
                : QAL_ALC_STEREO_SOFT;
            break;
        case QAL_OUT_SPEAKERS:
            alc_mode = QAL_ALC_STEREO_BASIC_SOFT;
            break;
        case QAL_OUT_QUAD:
            alc_mode = QAL_ALC_QUAD_SOFT;
            break;
        case QAL_OUT_5POINT1:
            alc_mode = QAL_ALC_SURROUND_5_1_SOFT;
            break;
        case QAL_OUT_6POINT1:
            alc_mode = QAL_ALC_SURROUND_6_1_SOFT;
            break;
        case QAL_OUT_7POINT1:
            alc_mode = QAL_ALC_SURROUND_7_1_SOFT;
            break;
        default:
            alc_mode = QAL_ALC_ANY_SOFT;
            break;
        }
        out_attribs[n++] = QAL_ALC_OUTPUT_MODE_SOFT;
        out_attribs[n++] = alc_mode;
    }

    if (has_output_limiter_ext && n + 3 <= max_attribs) {
        out_attribs[n++] = QAL_ALC_OUTPUT_LIMITER_SOFT;
        out_attribs[n++] = output_limiter_enabled ? QAL_ALC_TRUE : QAL_ALC_FALSE;
    }

    out_attribs[n] = 0;
    return n;
}

size_t QAL_BuildDeviceAttribs(int hrtf_mode, bool has_hrtf_ext, int hrtf_index,
                              qal_output_mode_t out_mode, bool has_output_mode_ext,
                              int *out_attribs, size_t max_attribs)
{
    return QAL_BuildDeviceAttribsEx(hrtf_mode, has_hrtf_ext, hrtf_index,
                                    out_mode, has_output_mode_ext,
                                    false, false,
                                    out_attribs, max_attribs);
}

void QAL_HotplugInitState(qal_hotplug_state_t *state)
{
    if (!state)
        return;
    memset(state, 0, sizeof(*state));
}

qal_hotplug_action_t QAL_EvaluateHotplug(qal_hotplug_state_t *state, const qal_hotplug_input_t *in)
{
    if (!state || !in)
        return QAL_ACTION_NONE;

    const bool has_configured = (in->configured_device && in->configured_device[0] != '\0');
    const bool configured_present = has_configured &&
        QAL_DeviceListContains(in->available_devices, in->configured_device);

    /* 1. Explicit user device change takes top priority and bypasses backoff. */
    if (in->events & QAL_EV_USER_REOPEN) {
        state->next_retry_ms = 0;
        if (!in->has_reopen_ext)
            return QAL_ACTION_NEED_RESTART;
        return has_configured ? QAL_ACTION_REOPEN_CONFIGURED : QAL_ACTION_REOPEN_DEFAULT;
    }

    /* 2. Active device disconnected (or retrying after a failed reopen). */
    if (!in->device_connected || state->disconnected) {
        bool fresh_device_event = (in->events & (QAL_EV_DEVICE_ADDED | QAL_EV_DEFAULT_CHANGED | QAL_EV_USER_RESET_HRTF)) != 0;
        state->disconnected = true;
        if (!fresh_device_event && state->next_retry_ms > 0 && in->now_ms < state->next_retry_ms)
            return QAL_ACTION_NONE;

        if (!in->has_reopen_ext) {
            state->next_retry_ms = in->now_ms + QAL_HOTPLUG_RETRY_BACKOFF_MS;
            return QAL_ACTION_NEED_RESTART;
        }
        if (configured_present)
            return QAL_ACTION_REOPEN_CONFIGURED;
        return QAL_ACTION_REOPEN_DEFAULT;
    }

    /* 3. Explicit user HRTF mode change resets device in-place if supported,
     *    unless a simultaneous default/device change also needs a reopen. */
    if (in->events & QAL_EV_USER_RESET_HRTF) {
        bool also_default_changed = (in->events & QAL_EV_DEFAULT_CHANGED) &&
                                    (!has_configured || state->fallback_to_default);
        if (!also_default_changed && in->has_reset_ext)
            return QAL_ACTION_RESET_DEVICE;
        if (in->has_reopen_ext) {
            return (has_configured && !state->fallback_to_default && !also_default_changed)
                ? QAL_ACTION_REOPEN_CONFIGURED
                : QAL_ACTION_REOPEN_DEFAULT;
        }
        return QAL_ACTION_NEED_RESTART;
    }

    /* 4. Preferred device was previously unplugged; auto-restore when plugged back in. */
    if ((in->events & QAL_EV_DEVICE_ADDED) && state->fallback_to_default && configured_present) {
        return in->has_reopen_ext ? QAL_ACTION_REOPEN_CONFIGURED : QAL_ACTION_NEED_RESTART;
    }

    /* 5. Configured explicit device was removed -> migrate immediately to default. */
    if ((in->events & QAL_EV_DEVICE_REMOVED) && has_configured && !state->fallback_to_default) {
        if (in->available_devices && !configured_present) {
            return in->has_reopen_ext ? QAL_ACTION_REOPEN_DEFAULT : QAL_ACTION_NEED_RESTART;
        }
    }

    /* 6. System default playback device changed while following System Default
     *    (or while temporarily fallen back to System Default). */
    if ((in->events & QAL_EV_DEFAULT_CHANGED) && (!has_configured || state->fallback_to_default)) {
        return in->has_reopen_ext ? QAL_ACTION_REOPEN_DEFAULT : QAL_ACTION_NEED_RESTART;
    }

    return QAL_ACTION_NONE;
}

void QAL_NoteReopenResult(qal_hotplug_state_t *state, qal_hotplug_action_t action,
                          bool succeeded, bool configured_is_set, uint64_t now_ms)
{
    if (!state)
        return;

    if (succeeded) {
        state->disconnected = false;
        state->next_retry_ms = 0;
        if (action == QAL_ACTION_REOPEN_CONFIGURED) {
            state->fallback_to_default = false;
        } else if (action == QAL_ACTION_REOPEN_DEFAULT) {
            state->fallback_to_default = configured_is_set;
        }
    } else {
        state->disconnected = true;
        state->next_retry_ms = now_ms + QAL_HOTPLUG_RETRY_BACKOFF_MS;
        if (action == QAL_ACTION_REOPEN_CONFIGURED && configured_is_set) {
            state->fallback_to_default = true;
        }
    }
}

void S_ComputeBModelSoundOrigin(const float ent_origin[3],
                                const float model_mins[3],
                                const float model_maxs[3],
                                const float listener_pos[3],
                                bool nearest_point,
                                float out_origin[3])
{
    if (!ent_origin || !model_mins || !model_maxs || !out_origin)
        return;

    if (nearest_point && listener_pos) {
        for (int i = 0; i < 3; i++) {
            float lo = ent_origin[i] + model_mins[i];
            float hi = ent_origin[i] + model_maxs[i];
            if (lo > hi) {
                float tmp = lo;
                lo = hi;
                hi = tmp;
            }
            float p = listener_pos[i];
            if (p < lo)
                p = lo;
            else if (p > hi)
                p = hi;
            out_origin[i] = p;
        }
    } else {
        for (int i = 0; i < 3; i++) {
            out_origin[i] = ent_origin[i] + 0.5f * (model_mins[i] + model_maxs[i]);
        }
    }
}

static bool qal_is_placeholder_tag(const char *s)
{
    if (!s || !*s)
        return true;
    return qal_stricmp(s, "unknown artist") == 0 ||
           qal_stricmp(s, "unknown title") == 0 ||
           qal_stricmp(s, "unknown") == 0 ||
           qal_stricmp(s, "none") == 0;
}

static bool qal_format_track_number(const char *in, char *out_buf, size_t out_size)
{
    if (!in || qal_strnicmp(in, "track", 5) != 0 || !in[5])
        return false;

    const char *digits = in + 5;
    while (*digits == ' ' || *digits == '_' || *digits == '-')
        digits++;
    if (!*digits)
        return false;

    for (const char *d = digits; *d; d++) {
        if (!isdigit((unsigned char)*d))
            return false;
    }

    snprintf(out_buf, out_size, "Track %s", digits);
    return true;
}

void S_FormatMusicDisplayTitle(const char *tag_artist,
                               const char *tag_title,
                               const char *raw_path_or_name,
                               char *out_buf,
                               size_t out_size)
{
    if (!out_buf || out_size == 0)
        return;
    out_buf[0] = '\0';

    char artist[96];
    char title[128];
    qal_copy_sanitized(tag_artist, artist, sizeof(artist));
    qal_copy_sanitized(tag_title, title, sizeof(title));

    if (qal_is_placeholder_tag(artist))
        artist[0] = '\0';
    if (qal_is_placeholder_tag(title))
        title[0] = '\0';

    if (title[0]) {
        char pretty_title[128];
        if (qal_format_track_number(title, pretty_title, sizeof(pretty_title)))
            snprintf(title, sizeof(title), "%s", pretty_title);
    }

    if (artist[0] && title[0]) {
        snprintf(out_buf, out_size, "%s - %s", artist, title);
        return;
    }
    if (title[0]) {
        snprintf(out_buf, out_size, "%s", title);
        return;
    }

    if (!raw_path_or_name || !*raw_path_or_name)
        return;

    /* Extract basename after last '/' or '\\' */
    const char *base = raw_path_or_name;
    for (const char *p = raw_path_or_name; *p; p++) {
        if (*p == '/' || *p == '\\')
            base = p + 1;
    }

    char stem[128];
    qal_copy_sanitized(base, stem, sizeof(stem));
    if (!stem[0])
        return;

    /* Strip known audio extension */
    char *dot = strrchr(stem, '.');
    if (dot && dot != stem) {
        if (qal_stricmp(dot, ".ogg") == 0 ||
            qal_stricmp(dot, ".flac") == 0 ||
            qal_stricmp(dot, ".opus") == 0 ||
            qal_stricmp(dot, ".mp3") == 0 ||
            qal_stricmp(dot, ".wav") == 0 ||
            qal_stricmp(dot, ".mid") == 0 ||
            qal_stricmp(dot, ".midi") == 0 ||
            qal_stricmp(dot, ".adp") == 0 ||
            qal_stricmp(dot, ".dms") == 0 ||
            qal_stricmp(dot, ".mus") == 0) {
            *dot = '\0';
        }
    }

    /* Friendly formatting for "track02" -> "Track 02" */
    if (qal_format_track_number(stem, out_buf, out_size))
        return;

    /* Replace underscores with spaces for cleaner display */
    for (char *p = stem; *p; p++) {
        if (*p == '_')
            *p = ' ';
    }

    snprintf(out_buf, out_size, "%s", stem);
}

float S_ComputeToastAlpha(int mode, uint64_t now_ms, uint64_t start_ms, uint64_t duration_ms)
{
    if (mode <= 0)
        return 0.0f;
    if (mode >= 2)
        return 1.0f;
    if (duration_ms == 0 || now_ms < start_ms)
        return 0.0f;

    uint64_t elapsed = now_ms - start_ms;
    if (elapsed >= duration_ms)
        return 0.0f;

    const uint64_t fade_in_ms = 250ULL;
    const uint64_t fade_out_ms = 750ULL;

    if (elapsed < fade_in_ms) {
        return (float)elapsed / (float)fade_in_ms;
    }
    if (duration_ms > fade_out_ms && elapsed > duration_ms - fade_out_ms) {
        uint64_t rem = duration_ms - elapsed;
        return (float)rem / (float)fade_out_ms;
    }
    return 1.0f;
}

static bool qal_ieq_ci(const char *a, const char *b)
{
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool qal_contains_ci(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen)
            return true;
    }
    return false;
}

int QAL_ResolveResamplerIndex(const char *mode_str,
                              const char *const *names,
                              int count,
                              int default_idx)
{
    if (count <= 0)
        return 0;
    if (default_idx < 0 || default_idx >= count)
        default_idx = 0;
    if (!mode_str || !mode_str[0] || qal_ieq_ci(mode_str, "default") || qal_ieq_ci(mode_str, "auto"))
        return default_idx;

    /* Numeric index directly (e.g. "0", "1", "2") */
    bool all_digits = true;
    for (const char *p = mode_str; *p; p++) {
        if (!isdigit((unsigned char)*p)) {
            all_digits = false;
            break;
        }
    }
    if (all_digits) {
        int idx = atoi(mode_str);
        if (idx >= 0 && idx < count)
            return idx;
        return default_idx;
    }

    if (!names)
        return default_idx;

    /* Pass 1: exact case-insensitive match */
    for (int i = 0; i < count; i++) {
        if (names[i] && qal_ieq_ci(names[i], mode_str))
            return i;
    }

    /* Pass 2: case-insensitive substring match (e.g. "cubic" -> "Cubic Spline", "bsinc" -> "Fast BSinc12") */
    for (int i = 0; i < count; i++) {
        if (names[i] && qal_contains_ci(names[i], mode_str))
            return i;
    }

    return default_idx;
}

static inline int16_t dma_read_s16(const uint8_t *p)
{
    int16_t v = 0;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline void dma_write_s16(uint8_t *p, int16_t v)
{
    memcpy(p, &v, sizeof(v));
}

void DMA_ResamplePCM(const void *src, int src_samples,
                     int width, int channels,
                     void *dst, int out_samples,
                     int64_t fracstep, bool linear_interp)
{
    if (!src || !dst || src_samples <= 0 || out_samples <= 0)
        return;
    if (width != 1 && width != 2)
        return;
    if (channels != 1 && channels != 2)
        return;
    if (fracstep < 1)
        fracstep = 1;

    const uint8_t *s8 = (const uint8_t *)src;
    uint8_t *d8 = (uint8_t *)dst;
    const int last = src_samples - 1;

    int64_t frac = 0;
    for (int i = 0; i < out_samples; i++, frac += fracstep) {
        int j = (int)(frac >> 8);
        if (j > last) j = last;
        int j1 = (j < last) ? (j + 1) : last;
        int alpha = linear_interp ? (int)(frac & 0xff) : 0;

        for (int ch = 0; ch < channels; ch++) {
            int idx0 = j * channels + ch;
            int idx1 = j1 * channels + ch;
            int oidx = i * channels + ch;

            if (width == 1) {
                /* 8-bit unsigned PCM [0..255] */
                int a = (int)s8[idx0];
                int b = (int)s8[idx1];
                int v = a + (((b - a) * alpha) >> 8);
                if (v < 0) v = 0;
                if (v > 255) v = 255;
                d8[oidx] = (uint8_t)v;
            } else {
                /* 16-bit signed host-endian PCM [-32768..32767] (endian-safe; #128) */
                int a = (int)dma_read_s16(s8 + idx0 * 2);
                int b = (int)dma_read_s16(s8 + idx1 * 2);
                int v = a + (((b - a) * alpha) >> 8);
                if (v < -32768) v = -32768;
                if (v > 32767) v = 32767;
                dma_write_s16(d8 + oidx * 2, (int16_t)v);
            }
        }
    }
}

int S_ClampFocusLevel(int auto_focus)
{
    if (auto_focus < 0)
        return 0;
    if (auto_focus > 2)
        return 2;
    return auto_focus;
}

bool S_ShouldAudioBeActive(int window_active_level, int auto_focus_level)
{
    int clamped_window = S_ClampFocusLevel(window_active_level);
    int clamped_policy = S_ClampFocusLevel(auto_focus_level);
    return clamped_window >= clamped_policy;
}

int S_FocusLevelFromMuteUnfocused(bool mute_when_unfocused, int current_auto_focus)
{
    if (mute_when_unfocused)
        return 2;

    int cur = S_ClampFocusLevel(current_auto_focus);
    return (cur >= 2) ? 0 : cur;
}

bool S_MuteUnfocusedFromFocusLevel(int auto_focus_level)
{
    return S_ClampFocusLevel(auto_focus_level) >= 2;
}

const char *S_FocusPolicyToString(int auto_focus_level)
{
    switch (S_ClampFocusLevel(auto_focus_level)) {
    case 0:  return "off (always play)";
    case 1:  return "minimized only";
    default: return "on (silence when unfocused)";
    }
}
