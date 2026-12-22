/*
Copyright (C) 2026 fnTech2 contributors

Adapted in part from fnTech3's shared input compatibility module
(https://github.com/themuffinator/fnTech3).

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

#include "client/input_policy.h"

#include <limits.h>
#include <math.h>
#include <string.h>

static int64_t clamp_i64(int64_t value, int64_t lo, int64_t hi)
{
    if (value < lo)
        return lo;
    if (value > hi)
        return hi;
    return value;
}

static float clamp_f(float value, float lo, float hi)
{
    if (value < lo)
        return lo;
    if (value > hi)
        return hi;
    return value;
}

static char ascii_tolower(char c)
{
    if (c >= 'A' && c <= 'Z')
        return (char)(c - 'A' + 'a');
    return c;
}

in_pointer_owner_t IN_ResolvePointerOwner(in_pointer_owner_inputs_t inputs)
{
    if (inputs.key_dest & inputs.console_mask) {
        return inputs.console_uses_absolute_pointer
            ? IN_POINTER_CONSOLE
            : IN_POINTER_GAMEPLAY;
    }

    if (inputs.key_dest & inputs.menu_mask) {
        return IN_POINTER_MENU;
    }

    return IN_POINTER_GAMEPLAY;
}

bool IN_PointerOwnerReportsAbsolute(in_pointer_owner_t owner)
{
    return owner == IN_POINTER_MENU;
}

in_pointer_mode_t IN_ResolvePointerMode(in_pointer_mode_inputs_t inputs)
{
    in_pointer_mode_t mode;
    memset(&mode, 0, sizeof(mode));

    if (inputs.headless || !inputs.focused || inputs.minimized) {
        mode.show_system_cursor = true;
        return mode;
    }

    // Keep the native cursor until the retained UI has a drawable pointer.
    if (inputs.retained_ui && (inputs.owner == IN_POINTER_MENU || inputs.owner == IN_POINTER_CONSOLE)) {
        mode.drive_input = true;
        mode.report_absolute = true;
        mode.show_system_cursor = !inputs.pointer_in_window || !inputs.retained_cursor_drawn;
        return mode;
    }

    switch (inputs.owner) {
    case IN_POINTER_MENU:
        mode.drive_input = true;
        mode.report_absolute = true;
        mode.relative_motion = false;
        // Never confine/clamp the OS mouse to window bounds in menus.
        mode.confine_to_window = false;
        mode.show_system_cursor = !(inputs.fullscreen &&
                                    inputs.menu_hides_system_cursor &&
                                    inputs.pointer_in_window);
        mode.recenter_pointer = false;
        return mode;

    case IN_POINTER_CONSOLE:
        mode.drive_input = false;
        mode.report_absolute = false;
        mode.relative_motion = false;
        mode.confine_to_window = false;
        mode.show_system_cursor = !(inputs.fullscreen && inputs.pointer_in_window);
        mode.recenter_pointer = false;
        return mode;

    case IN_POINTER_GAMEPLAY:
    default:
        if (!inputs.relative_available || inputs.nograb) {
            mode.drive_input = false;
            mode.report_absolute = false;
            mode.relative_motion = false;
            mode.confine_to_window = false;
            mode.show_system_cursor = !(inputs.fullscreen &&
                                        !inputs.nograb &&
                                        inputs.pointer_in_window);
            mode.recenter_pointer = false;
            return mode;
        }

        mode.drive_input = true;
        mode.report_absolute = false;
        mode.relative_motion = true;
        mode.confine_to_window = true;
        mode.show_system_cursor = false;
        mode.recenter_pointer = true;
        return mode;
    }
}

bool IN_PointerModeEqual(in_pointer_mode_t a, in_pointer_mode_t b)
{
    return a.drive_input == b.drive_input &&
           a.report_absolute == b.report_absolute &&
           a.relative_motion == b.relative_motion &&
           a.confine_to_window == b.confine_to_window &&
           a.show_system_cursor == b.show_system_cursor &&
           a.recenter_pointer == b.recenter_pointer;
}

static int64_t floor_div_i64(int64_t num, int64_t den)
{
    int64_t q = num / den;
    int64_t r = num % den;
    if (r < 0)
        q--;
    return q;
}

bool IN_PointerInBounds(int x, int y, int width, int height)
{
    return width > 0 && height > 0 && x >= 0 && x < width && y >= 0 && y < height;
}

bool IN_FloatPointerInBounds(float x, float y, float width, float height)
{
    return isfinite(x) && isfinite(y) && isfinite(width) && isfinite(height) &&
           width > 0.0f && height > 0.0f &&
           x >= 0.0f && x < width && y >= 0.0f && y < height;
}

in_pointer_pos_t IN_ProjectPointerToDrawable(
    int host_x, int host_y,
    int host_width, int host_height,
    int drawable_width, int drawable_height)
{
    in_pointer_pos_t out = { 0, 0 };

    if (drawable_width <= 0 || drawable_height <= 0)
        return out;

    if (host_width <= 0 || host_height <= 0) {
        out.x = host_x;
        out.y = host_y;
        return out;
    }

    if (host_width == drawable_width && host_height == drawable_height) {
        out.x = host_x;
        out.y = host_y;
        return out;
    }

    int64_t scaled_x = floor_div_i64((int64_t)host_x * (int64_t)drawable_width, (int64_t)host_width);
    int64_t scaled_y = floor_div_i64((int64_t)host_y * (int64_t)drawable_height, (int64_t)host_height);

    out.x = (int)clamp_i64(scaled_x, INT_MIN, INT_MAX);
    out.y = (int)clamp_i64(scaled_y, INT_MIN, INT_MAX);
    return out;
}

in_pointer_pos_t IN_ProjectFloatPointerToDrawable(
    float host_x, float host_y,
    int host_width, int host_height,
    int drawable_width, int drawable_height)
{
    in_pointer_pos_t out = { 0, 0 };

    if (drawable_width <= 0 || drawable_height <= 0)
        return out;

    double dx = isfinite(host_x) ? (double)host_x : 0.0;
    double dy = isfinite(host_y) ? (double)host_y : 0.0;

    double scaled_x = dx;
    double scaled_y = dy;
    if (host_width > 0 && host_height > 0 &&
        (host_width != drawable_width || host_height != drawable_height)) {
        scaled_x = (dx * (double)drawable_width) / (double)host_width;
        scaled_y = (dy * (double)drawable_height) / (double)host_height;
    }

    double floored_x = floor(scaled_x);
    double floored_y = floor(scaled_y);

    if (!isfinite(floored_x))
        out.x = 0;
    else if (floored_x >= (double)INT_MAX)
        out.x = INT_MAX;
    else if (floored_x <= (double)INT_MIN)
        out.x = INT_MIN;
    else
        out.x = (int)floored_x;

    if (!isfinite(floored_y))
        out.y = 0;
    else if (floored_y >= (double)INT_MAX)
        out.y = INT_MAX;
    else if (floored_y <= (double)INT_MIN)
        out.y = INT_MIN;
    else
        out.y = (int)floored_y;

    return out;
}

float IN_FiniteOr(float value, float fallback)
{
    return isfinite(value) ? value : fallback;
}

double IN_FiniteOrDouble(double value, double fallback)
{
    return isfinite(value) ? value : fallback;
}

int IN_SaturatingAddInt(int a, int b)
{
    int64_t sum = (int64_t)a + (int64_t)b;
    if (sum > INT_MAX)
        return INT_MAX;
    if (sum < INT_MIN)
        return INT_MIN;
    return (int)sum;
}

unsigned IN_SaturatingAddUnsigned(unsigned a, unsigned b)
{
    if (b > UINT_MAX - a)
        return UINT_MAX;
    return a + b;
}

int IN_TruncateFiniteFloatToInt(float value)
{
    if (!isfinite(value))
        return 0;
    if (value >= (float)INT_MAX)
        return INT_MAX;
    if (value <= (float)INT_MIN)
        return INT_MIN;
    return (int)value;
}

float IN_FiniteAngleForShort(float angle)
{
    if (!isfinite(angle))
        return 0.0f;

    // Reduce large angles before ANGLE2SHORT so float->int conversion never UB-overflows.
    float wrapped = fmodf(angle, 360.0f);
    if (!isfinite(wrapped))
        return 0.0f;
    if (wrapped < 0.0f)
        wrapped += 360.0f;
    return wrapped;
}

bool IN_IsCanonicalCommandSegment(const char *segment, const char *command)
{
    if (!segment || !command || !*command)
        return false;

    while (*segment == ' ' || *segment == '\t')
        segment++;

    while (*command) {
        if (ascii_tolower(*segment) != ascii_tolower(*command))
            return false;
        segment++;
        command++;
    }

    while (*segment == ' ' || *segment == '\t')
        segment++;

    return *segment == '\0';
}

bool IN_ParseUnsignedInputArg(const char *text, unsigned *out_value)
{
    if (!text || !*text || !out_value)
        return false;

    unsigned acc = 0;
    for (const char *p = text; *p; p++) {
        if (*p < '0' || *p > '9')
            return false;
        unsigned digit = (unsigned)(*p - '0');
        if (acc > (UINT_MAX - digit) / 10u)
            return false;
        acc = acc * 10u + digit;
    }

    *out_value = acc;
    return true;
}

bool IN_ParseSignedInputArg(const char *text, int *out_value)
{
    if (!text || !*text || !out_value)
        return false;

    bool negative = false;
    const char *p = text;
    if (*p == '-') {
        negative = true;
        p++;
    } else if (*p == '+') {
        p++;
    }

    if (!*p)
        return false;

    uint64_t limit = negative ? ((uint64_t)INT_MAX + 1ull) : (uint64_t)INT_MAX;
    uint64_t acc = 0;
    for (; *p; p++) {
        if (*p < '0' || *p > '9')
            return false;
        uint64_t digit = (uint64_t)(*p - '0');
        if (acc > (limit - digit) / 10ull)
            return false;
        acc = acc * 10ull + digit;
    }

    if (negative) {
        if (acc == (uint64_t)INT_MAX + 1ull)
            *out_value = INT_MIN;
        else
            *out_value = -(int)acc;
    } else {
        *out_value = (int)acc;
    }
    return true;
}

unsigned IN_BoundedElapsedMs(unsigned start_ms, unsigned end_ms, unsigned max_elapsed_ms)
{
    unsigned elapsed = end_ms - start_ms; // deliberate unsigned wraparound
    if (elapsed > max_elapsed_ms)
        return max_elapsed_ms;
    return elapsed;
}

in_generation_tag_t IN_ParseGenerationTag(const char *text)
{
    in_generation_tag_t tag = { false, false, 0 };
    if (!text)
        return tag;

    const size_t prefix_len = sizeof(IN_COMMAND_GEN_PREFIX) - 1;
    if (strncmp(text, IN_COMMAND_GEN_PREFIX, prefix_len) != 0)
        return tag;

    tag.tagged = true;
    unsigned parsed = 0;
    if (IN_ParseUnsignedInputArg(text + prefix_len, &parsed)) {
        tag.valid = true;
        tag.value = parsed;
    }
    return tag;
}

bool IN_RemoveHeldInputSource(int sources[2], int key)
{
    if (!sources || key == 0)
        return false;

    if (sources[0] == key) {
        sources[0] = sources[1];
        sources[1] = 0;
        return true;
    }

    if (sources[1] == key) {
        sources[1] = 0;
        return true;
    }

    return false;
}

float IN_MouseCpiAxisMultiplier(float counts_per_inch)
{
    counts_per_inch = IN_FiniteOr(counts_per_inch, 0.0f);
    if (counts_per_inch <= 0.0f)
        return 1.0f;
    // Matches fnTech3/Quake Live: 1.0 / 0.022 ~= 45.454545 so cm/360 scales cleanly
    // when multiplied by m_yaw/m_pitch (default 0.022).
    return 1.0f / 0.022f;
}

in_mouse_result_t IN_TransformMouseMotion(float raw_x, float raw_y, const in_mouse_params_t *params)
{
    in_mouse_result_t out;
    memset(&out, 0, sizeof(out));

    if (!params)
        return out;

    float mx = IN_FiniteOr(raw_x, 0.0f);
    float my = IN_FiniteOr(raw_y, 0.0f);
    float sens = IN_FiniteOr(params->sensitivity, 0.0f);
    float accel = IN_FiniteOr(params->acceleration, 0.0f);
    float offset = IN_FiniteOr(params->accel_offset, 0.0f);
    float power = IN_FiniteOr(params->accel_power, 2.0f);
    float cap = IN_FiniteOr(params->sensitivity_cap, 0.0f);
    float cpi = IN_FiniteOr(params->counts_per_inch, 0.0f);
    float fov_scale = IN_FiniteOr(params->fov_scale, 1.0f);

    if (fov_scale <= 0.0f)
        fov_scale = 1.0f;

    int frame_msec = params->frame_msec > 0 ? params->frame_msec : 1;

    if (params->style == IN_ACCEL_STYLE_CLASSIC) {
        // Classic Q2 / Q2PRO behavior: m_accel in [0, 1] scales sensitivity by
        // per-frame raw magnitude, preserving existing Q2 configs verbatim.
        float classic_accel = clamp_f(accel, 0.0f, 1.0f);
        float mag = hypotf(mx, my);
        float rate = mag / (float)frame_msec;
        float eff = sens;
        if (classic_accel > 0.0f && mag > 0.0f)
            eff += mag * classic_accel;
        if (cap > 0.0f && eff > cap)
            eff = cap;
        eff *= fov_scale;

        out.rate = IN_FiniteOr(rate, 0.0f);
        out.effective_sensitivity = IN_FiniteOr(eff, 0.0f);
        out.x = IN_FiniteOr(mx * out.effective_sensitivity, 0.0f);
        out.y = IN_FiniteOr(my * out.effective_sensitivity, 0.0f);
        out.cpi_enabled = false;
        return out;
    }

    if (params->style == IN_ACCEL_STYLE_POWER) {
        // Rate-based power curve with optional offset (ioq3 / Quake3 style 1).
        float mag = hypotf(mx, my);
        float rate = mag / (float)frame_msec;
        float eff = sens;
        float min_offset = offset > 0.0f ? offset : 0.0f;
        float exponent = power - 1.0f;
        if (accel > 0.0f && rate > min_offset) {
            float accel_base = rate - min_offset;
            float accel_term = (exponent == 0.0f)
                ? accel
                : accel * powf(accel_base, exponent);
            if (isfinite(accel_term) && accel_term > 0.0f)
                eff += accel_term;
        }
        if (cap > 0.0f && eff > cap)
            eff = cap;
        eff *= fov_scale;

        out.rate = IN_FiniteOr(rate, 0.0f);
        out.effective_sensitivity = IN_FiniteOr(eff, 0.0f);
        out.x = IN_FiniteOr(mx * out.effective_sensitivity, 0.0f);
        out.y = IN_FiniteOr(my * out.effective_sensitivity, 0.0f);
        out.cpi_enabled = false;
        return out;
    }

    // IN_ACCEL_STYLE_CPI (fnTech3 / Quake Live model):
    // Optional CPI conversion (counts -> cm), signed power acceleration with
    // offset, and optional sensitivity cap.
    const bool use_cpi = (cpi > 0.0f);
    double work_x = (double)mx;
    double work_y = (double)my;

    if (use_cpi) {
        // Convert counts to centimeters (2.54 cm / inch).
        double cm_per_count = 2.54 / (double)cpi;
        work_x *= cm_per_count;
        work_y *= cm_per_count;
    }

    double mag = hypot(work_x, work_y);
    double rate = mag / (double)frame_msec;
    double eff = (double)sens;
    double min_offset = offset > 0.0f ? (double)offset : 0.0;

    if (accel != 0.0f && rate > min_offset) {
        double excess = rate - min_offset;
        double clamped_power = (double)clamp_f(power, 1.0f, 10.0f);
        double term = pow(fabs((double)accel) * excess, clamped_power - 1.0);
        if (isfinite(term)) {
            if (accel > 0.0f)
                eff += term;
            else
                eff -= term;
        }
    }

    if (eff < 0.0)
        eff = 0.0;
    if (cap > 0.0f && eff > (double)cap)
        eff = (double)cap;

    eff *= (double)fov_scale;

    out.cpi_enabled = use_cpi;
    out.rate = (float)IN_FiniteOrDouble(rate, 0.0);
    out.effective_sensitivity = (float)IN_FiniteOrDouble(eff, 0.0);
    out.x = (float)IN_FiniteOrDouble(work_x * eff, 0.0);
    out.y = (float)IN_FiniteOrDouble(work_y * eff, 0.0);
    return out;
}

void IN_ViewFilter_Init(in_view_angle_filter_t *filter)
{
    if (!filter)
        return;
    memset(filter, 0, sizeof(*filter));
    filter->window_size = 1;
}

void IN_ViewFilter_Reset(in_view_angle_filter_t *filter, in_view_angles_t current)
{
    if (!filter)
        return;

    current.pitch = IN_FiniteOr(current.pitch, 0.0f);
    current.yaw = IN_FiniteOr(current.yaw, 0.0f);

    memset(filter, 0, sizeof(*filter));
    filter->window_size = 1;
    filter->unfiltered = current;
    filter->last_visible = current;
    filter->initialized = true;
}

void IN_ViewFilter_Synchronize(in_view_angle_filter_t *filter, in_view_angles_t current)
{
    if (!filter)
        return;

    current.pitch = IN_FiniteOr(current.pitch, 0.0f);
    current.yaw = IN_FiniteOr(current.yaw, 0.0f);

    if (!filter->initialized) {
        IN_ViewFilter_Reset(filter, current);
        return;
    }

    float dpitch = current.pitch - filter->last_visible.pitch;
    float dyaw = current.yaw - filter->last_visible.yaw;
    if (dpitch == 0.0f && dyaw == 0.0f)
        return;

    filter->unfiltered.pitch = IN_FiniteOr(filter->unfiltered.pitch + dpitch, current.pitch);
    filter->unfiltered.yaw = IN_FiniteOr(filter->unfiltered.yaw + dyaw, current.yaw);

    for (int i = 0; i < filter->history_count; i++) {
        filter->history[i].pitch = IN_FiniteOr(filter->history[i].pitch + dpitch, current.pitch);
        filter->history[i].yaw = IN_FiniteOr(filter->history[i].yaw + dyaw, current.yaw);
    }

    filter->last_visible = current;
}

in_view_angles_t IN_ViewFilter_Begin(in_view_angle_filter_t *filter, in_view_angles_t current, int requested_samples)
{
    current.pitch = IN_FiniteOr(current.pitch, 0.0f);
    current.yaw = IN_FiniteOr(current.yaw, 0.0f);

    if (!filter)
        return current;

    int window = requested_samples;
    if (window < 1)
        window = 1;
    if (window > IN_VIEW_FILTER_MAX_SAMPLES)
        window = IN_VIEW_FILTER_MAX_SAMPLES;

    if (!filter->initialized) {
        IN_ViewFilter_Reset(filter, current);
    } else {
        IN_ViewFilter_Synchronize(filter, current);
    }

    if (window == 1) {
        filter->window_size = 1;
        filter->history_count = 0;
        filter->history_index = 0;
        filter->unfiltered = current;
        filter->last_visible = current;
        filter->in_frame = true;
        return current;
    }

    if (filter->window_size != window) {
        filter->window_size = window;
        filter->history_count = 0;
        filter->history_index = 0;
        filter->unfiltered = current;
        filter->last_visible = current;
    }

    filter->in_frame = true;
    return filter->unfiltered;
}

in_view_angles_t IN_ViewFilter_End(in_view_angle_filter_t *filter, in_view_angles_t updated)
{
    updated.pitch = IN_FiniteOr(updated.pitch, 0.0f);
    updated.yaw = IN_FiniteOr(updated.yaw, 0.0f);

    if (!filter)
        return updated;

    filter->in_frame = false;
    filter->unfiltered = updated;

    if (filter->window_size <= 1) {
        filter->last_visible = updated;
        return updated;
    }

    filter->history[filter->history_index] = updated;
    filter->history_index = (filter->history_index + 1) % filter->window_size;
    if (filter->history_count < filter->window_size)
        filter->history_count++;

    double sum_pitch = 0.0;
    double sum_yaw = 0.0;
    for (int i = 0; i < filter->history_count; i++) {
        sum_pitch += (double)filter->history[i].pitch;
        sum_yaw += (double)filter->history[i].yaw;
    }

    in_view_angles_t visible;
    visible.pitch = (float)(sum_pitch / (double)filter->history_count);
    visible.yaw = (float)(sum_yaw / (double)filter->history_count);
    filter->last_visible = visible;
    return visible;
}

float IN_NormalizeSignedAxis16(int16_t raw_axis)
{
    if (raw_axis < 0)
        return clamp_f((float)raw_axis / 32768.0f, -1.0f, 0.0f);
    return clamp_f((float)raw_axis / 32767.0f, 0.0f, 1.0f);
}

in_stick_vec_t IN_ShapeRadialStick(float raw_x, float raw_y, float deadzone, float response_curve)
{
    in_stick_vec_t out = { 0.0f, 0.0f, 0.0f };

    float x = clamp_f(IN_FiniteOr(raw_x, 0.0f), -1.0f, 1.0f);
    float y = clamp_f(IN_FiniteOr(raw_y, 0.0f), -1.0f, 1.0f);
    float dz = clamp_f(IN_FiniteOr(deadzone, 0.15f), 0.0f, 0.95f);
    float curve = clamp_f(IN_FiniteOr(response_curve, 1.0f), 0.25f, 4.0f);

    float mag = hypotf(x, y);
    if (!isfinite(mag) || mag <= dz || mag <= 1e-6f)
        return out;

    float clamped_mag = mag > 1.0f ? 1.0f : mag;
    float norm = (clamped_mag - dz) / (1.0f - dz);
    norm = clamp_f(norm, 0.0f, 1.0f);

    float shaped = (curve == 1.0f) ? norm : powf(norm, curve);
    if (!isfinite(shaped) || shaped <= 0.0f)
        return out;

    float scale = shaped / mag;
    out.x = IN_FiniteOr(x * scale, 0.0f);
    out.y = IN_FiniteOr(y * scale, 0.0f);
    out.magnitude = shaped;
    return out;
}

float IN_ShapeTrigger(float raw_value, float deadzone)
{
    float v = clamp_f(IN_FiniteOr(raw_value, 0.0f), 0.0f, 1.0f);
    float dz = clamp_f(IN_FiniteOr(deadzone, 0.10f), 0.0f, 0.95f);

    if (v <= dz)
        return 0.0f;

    return clamp_f((v - dz) / (1.0f - dz), 0.0f, 1.0f);
}

int IN_StrongerJoystickAxis(int a, int b)
{
    int abs_a = (a == INT_MIN) ? INT_MAX : (a < 0 ? -a : a);
    int abs_b = (b == INT_MIN) ? INT_MAX : (b < 0 ? -b : b);
    return (abs_b > abs_a) ? b : a;
}

int IN_ModifierPair_Update(in_modifier_pair_t *pair, bool is_right, bool down)
{
    if (!pair)
        return 0;

    bool was_down = (pair->left_down != 0) || (pair->right_down != 0);
    if (is_right)
        pair->right_down = down ? 1u : 0u;
    else
        pair->left_down = down ? 1u : 0u;

    bool now_down = (pair->left_down != 0) || (pair->right_down != 0);
    if (!was_down && now_down)
        return 1;
    if (was_down && !now_down)
        return -1;
    return 0;
}

bool IN_ModifierPair_IsDown(const in_modifier_pair_t *pair)
{
    return pair && (pair->left_down != 0 || pair->right_down != 0);
}

void IN_ModifierPair_Reset(in_modifier_pair_t *pair)
{
    if (!pair)
        return;
    pair->left_down = 0;
    pair->right_down = 0;
}

in_utf8_encoded_t IN_EncodeUtf8(uint32_t codepoint)
{
    in_utf8_encoded_t out;
    memset(&out, 0, sizeof(out));

    if (codepoint > 0x10ffffu || (codepoint >= 0xd800u && codepoint <= 0xdfffu))
        return out;

    if (codepoint <= 0x7fu) {
        out.bytes[0] = (uint8_t)codepoint;
        out.size = 1;
    } else if (codepoint <= 0x7ffu) {
        out.bytes[0] = (uint8_t)(0xc0u | (codepoint >> 6));
        out.bytes[1] = (uint8_t)(0x80u | (codepoint & 0x3fu));
        out.size = 2;
    } else if (codepoint <= 0xffffu) {
        out.bytes[0] = (uint8_t)(0xe0u | (codepoint >> 12));
        out.bytes[1] = (uint8_t)(0x80u | ((codepoint >> 6) & 0x3fu));
        out.bytes[2] = (uint8_t)(0x80u | (codepoint & 0x3fu));
        out.size = 3;
    } else {
        out.bytes[0] = (uint8_t)(0xf0u | (codepoint >> 18));
        out.bytes[1] = (uint8_t)(0x80u | ((codepoint >> 12) & 0x3fu));
        out.bytes[2] = (uint8_t)(0x80u | ((codepoint >> 6) & 0x3fu));
        out.bytes[3] = (uint8_t)(0x80u | (codepoint & 0x3fu));
        out.size = 4;
    }
    return out;
}

in_utf8_decoded_t IN_DecodeUtf8(const uint8_t *bytes, size_t length)
{
    in_utf8_decoded_t out = { 0, 0, false };
    if (!bytes || length == 0)
        return out;

    uint8_t b0 = bytes[0];
    if (b0 < 0x80u) {
        out.codepoint = b0;
        out.size = 1;
        out.valid = true;
        return out;
    }

    if (b0 >= 0xc2u && b0 <= 0xdfu) {
        if (length < 2 || (bytes[1] & 0xc0u) != 0x80u) {
            out.size = 1;
            return out;
        }
        out.codepoint = ((uint32_t)(b0 & 0x1fu) << 6) | (uint32_t)(bytes[1] & 0x3fu);
        out.size = 2;
        out.valid = true;
        return out;
    }

    if (b0 >= 0xe0u && b0 <= 0xefu) {
        if (length < 3 || (bytes[1] & 0xc0u) != 0x80u || (bytes[2] & 0xc0u) != 0x80u) {
            out.size = 1;
            return out;
        }
        uint32_t cp = ((uint32_t)(b0 & 0x0fu) << 12) |
                      ((uint32_t)(bytes[1] & 0x3fu) << 6) |
                      (uint32_t)(bytes[2] & 0x3fu);
        if (cp < 0x800u || (cp >= 0xd800u && cp <= 0xdfffu)) {
            out.size = 1;
            return out;
        }
        out.codepoint = cp;
        out.size = 3;
        out.valid = true;
        return out;
    }

    if (b0 >= 0xf0u && b0 <= 0xf4u) {
        if (length < 4 ||
            (bytes[1] & 0xc0u) != 0x80u ||
            (bytes[2] & 0xc0u) != 0x80u ||
            (bytes[3] & 0xc0u) != 0x80u) {
            out.size = 1;
            return out;
        }
        uint32_t cp = ((uint32_t)(b0 & 0x07u) << 18) |
                      ((uint32_t)(bytes[1] & 0x3fu) << 12) |
                      ((uint32_t)(bytes[2] & 0x3fu) << 6) |
                      (uint32_t)(bytes[3] & 0x3fu);
        if (cp < 0x10000u || cp > 0x10ffffu) {
            out.size = 1;
            return out;
        }
        out.codepoint = cp;
        out.size = 4;
        out.valid = true;
        return out;
    }

    out.size = 1;
    return out;
}

void IN_Utf16Decoder_Reset(in_utf16_decoder_t *decoder)
{
    if (!decoder)
        return;
    decoder->pending_high_surrogate = 0;
}

bool IN_Utf16Decoder_Consume(in_utf16_decoder_t *decoder, uint16_t unit, uint32_t *out_codepoint)
{
    if (!decoder || !out_codepoint)
        return false;

    if (unit >= 0xd800u && unit <= 0xdbffu) {
        decoder->pending_high_surrogate = unit;
        return false;
    }

    if (unit >= 0xdc00u && unit <= 0xdfffu) {
        if (decoder->pending_high_surrogate == 0)
            return false;
        uint32_t high = (uint32_t)(decoder->pending_high_surrogate - 0xd800u);
        uint32_t low = (uint32_t)(unit - 0xdc00u);
        decoder->pending_high_surrogate = 0;
        *out_codepoint = 0x10000u + ((high << 10) | low);
        return true;
    }

    decoder->pending_high_surrogate = 0;
    *out_codepoint = (uint32_t)unit;
    return true;
}

bool IN_AutoHop_ShouldEmitJump(bool enabled, bool jump_held, bool policy_allowed,
                               bool onground, bool inwater, bool prev_emitted)
{
    if (!jump_held) {
        return false;
    }
    if (!enabled || !policy_allowed) {
        return true;
    }
    if (inwater) {
        /* Keep continuous upward swim while underwater */
        return true;
    }
    /* Release in midair so FL_JUMPRELEASED / PMF_JUMP_HELD re-arms, then emit a
     * fresh jump press on the landing tick (or alternate if stuck grounded). */
    return onground && !prev_emitted;
}

void IN_AimAssist_Compute(const in_aim_assist_input_t *in, in_aim_assist_output_t *out)
{
    if (!out) {
        return;
    }
    out->slowdown_factor = 1.0f;
    out->delta_yaw_deg = 0.0f;
    out->delta_pitch_deg = 0.0f;
    out->engaged = false;

    if (!in || !in->allowed_in_session || !in->has_target) {
        return;
    }
    float strength = clamp_f(IN_FiniteOr(in->strength, 0.0f), 0.0f, 1.0f);
    if (strength <= 0.0f) {
        return;
    }

    float cone = clamp_f(IN_FiniteOr(in->cone_deg, 8.0f), 1.0f, 25.0f);
    float yaw_err = IN_FiniteOr(in->target_yaw_err_deg, 0.0f);
    float pitch_err = IN_FiniteOr(in->target_pitch_err_deg, 0.0f);
    float ang_err = hypotf(yaw_err, pitch_err);
    if (ang_err >= cone) {
        return;
    }

    float dist = IN_FiniteOr(in->target_dist, 0.0f);
    if (dist <= 8.0f || dist > 1600.0f) {
        return;
    }

    /* Smooth falloff inside cone and at long range */
    float cone_weight = 1.0f - (ang_err / cone);
    float dist_weight = (dist > 900.0f) ? clamp_f(1.0f - (dist - 900.0f) / 700.0f, 0.0f, 1.0f) : 1.0f;
    float weight = cone_weight * dist_weight * strength;
    if (weight <= 0.001f) {
        return;
    }

    out->engaged = true;
    /* Reticle slowdown (up to 55% at strength=1.0 directly on target) */
    out->slowdown_factor = clamp_f(1.0f - 0.55f * weight, 0.45f, 1.0f);

    /* Subtle rotational magnetism ONLY while player actively steers right stick */
    float dt = clamp_f(IN_FiniteOr(in->dt_sec, 0.0f), 0.0f, 0.1f);
    if (in->stick_moving && dt > 0.0f && ang_err > 0.35f) {
        float max_step = 75.0f * weight * dt;
        float step = (ang_err * 0.35f < max_step) ? (ang_err * 0.35f) : max_step;
        float scale = step / ang_err;
        out->delta_yaw_deg = yaw_err * scale;
        out->delta_pitch_deg = pitch_err * scale;
    }
}

void IN_Q1_ComputeJumpSwim(bool jump_held,
                           bool inwater,
                           bool smartjump_enabled,
                           float upspeed,
                           bool *out_want_jump_btn,
                           float *out_up_delta)
{
    if (out_want_jump_btn) {
        *out_want_jump_btn = false;
    }
    if (out_up_delta) {
        *out_up_delta = 0.0f;
    }
    if (!jump_held) {
        return;
    }
    if (upspeed < 0.0f) {
        upspeed = 0.0f;
    }
    if (out_up_delta) {
        *out_up_delta = upspeed;
    }
    if (out_want_jump_btn) {
        *out_want_jump_btn = !(smartjump_enabled && inwater);
    }
}

void IN_MouseCoalesce_Reset(in_mouse_coalesce_stats_t *stats)
{
    if (!stats)
        return;
    memset(stats, 0, sizeof(*stats));
}

void IN_MouseCoalesce_BeginBatch(in_mouse_coalesce_batch_t *batch)
{
    if (!batch)
        return;
    batch->dx = 0;
    batch->dy = 0;
    batch->report_count = 0;
}

void IN_MouseCoalesce_Accumulate(in_mouse_coalesce_batch_t *batch, int dx, int dy)
{
    if (!batch)
        return;
    batch->dx = IN_SaturatingAddInt(batch->dx, dx);
    batch->dy = IN_SaturatingAddInt(batch->dy, dy);
    if (batch->report_count < UINT32_MAX)
        batch->report_count++;
}

void IN_MouseCoalesce_RecordPoll(in_mouse_coalesce_stats_t *stats,
                                 uint32_t raw_reports,
                                 uint32_t coalesced_batches,
                                 uint64_t now_us)
{
    if (!stats)
        return;

    stats->polls++;
    stats->last_poll_reports = raw_reports;
    if (raw_reports == 0)
        return;

    if (coalesced_batches == 0)
        coalesced_batches = 1;

    stats->raw_reports += raw_reports;
    stats->coalesced_batches += coalesced_batches;
    if (raw_reports > stats->peak_reports_per_poll)
        stats->peak_reports_per_poll = raw_reports;

    if (stats->last_poll_us > 0 && now_us > stats->last_poll_us) {
        uint64_t dt_us = now_us - stats->last_poll_us;
        if (dt_us >= 100u && dt_us <= 250000u) {
            double inst_hz = ((double)raw_reports * 1000000.0) / (double)dt_us;
            if (inst_hz > 16000.0)
                inst_hz = 16000.0;
            if (stats->est_poll_hz <= 0.0f)
                stats->est_poll_hz = (float)inst_hz;
            else
                stats->est_poll_hz = (float)((double)stats->est_poll_hz * 0.85 + inst_hz * 0.15);
        }
    }
    stats->last_poll_us = now_us;
}

void IN_LateLook_Reset(in_late_look_t *ll)
{
    if (!ll)
        return;
    ll->pending_yaw_deg = 0.0f;
    ll->pending_pitch_deg = 0.0f;
    ll->has_pending = false;
}

void IN_LateLook_AccumulateRaw(in_late_look_t *ll, float delta_yaw_deg, float delta_pitch_deg)
{
    if (!ll)
        return;
    float dy = IN_FiniteOr(delta_yaw_deg, 0.0f);
    float dp = IN_FiniteOr(delta_pitch_deg, 0.0f);
    if (dy == 0.0f && dp == 0.0f)
        return;
    ll->pending_yaw_deg = IN_FiniteOr(ll->pending_yaw_deg + dy, 0.0f);
    ll->pending_pitch_deg = IN_FiniteOr(ll->pending_pitch_deg + dp, 0.0f);
    ll->has_pending = true;
}

bool IN_LateLook_ConsumeForCmd(in_late_look_t *ll, float *out_yaw_deg, float *out_pitch_deg)
{
    if (out_yaw_deg)
        *out_yaw_deg = 0.0f;
    if (out_pitch_deg)
        *out_pitch_deg = 0.0f;
    if (!ll || !ll->has_pending)
        return false;

    if (out_yaw_deg)
        *out_yaw_deg = ll->pending_yaw_deg;
    if (out_pitch_deg)
        *out_pitch_deg = ll->pending_pitch_deg;

    ll->pending_yaw_deg = 0.0f;
    ll->pending_pitch_deg = 0.0f;
    ll->has_pending = false;
    ll->cmds_consumed++;
    return true;
}

bool IN_LateLook_ApplyPresentation(const in_late_look_t *ll,
                                   bool enabled,
                                   bool allow_presentation,
                                   float base_pitch,
                                   float base_yaw,
                                   float delta_pitch_offset,
                                   float *out_pitch,
                                   float *out_yaw)
{
    float p = IN_FiniteOr(base_pitch, 0.0f);
    float y = IN_FiniteOr(base_yaw, 0.0f);

    if (!ll || !enabled || !allow_presentation || !ll->has_pending) {
        if (out_pitch) *out_pitch = p;
        if (out_yaw) *out_yaw = y;
        return false;
    }

    float dp = IN_FiniteOr(ll->pending_pitch_deg, 0.0f);
    float dy = IN_FiniteOr(ll->pending_yaw_deg, 0.0f);
    if (dp == 0.0f && dy == 0.0f) {
        if (out_pitch) *out_pitch = p;
        if (out_yaw) *out_yaw = y;
        return false;
    }

    float off = IN_FiniteOr(delta_pitch_offset, 0.0f);
    float world_pitch = fmodf(p + dp + off, 360.0f);
    if (world_pitch < -180.0f) world_pitch += 360.0f;
    if (world_pitch > 180.0f) world_pitch -= 360.0f;
    world_pitch = clamp_f(world_pitch, -89.0f, 89.0f);

    if (out_pitch) *out_pitch = world_pitch - off;
    if (out_yaw) *out_yaw = IN_FiniteOr(y + dy, y);
    return true;
}

static bool ascii_contains_icase(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !*needle)
        return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && ascii_tolower(p[i]) == ascii_tolower(needle[i]))
            i++;
        if (i == nlen)
            return true;
    }
    return false;
}

bool IN_Pad_IsVirtualRemapperName(const char *name)
{
    if (!name || !name[0])
        return false;
    static const char *const kMarkers[] = {
        "steam virtual",
        "vigem",
        "ds4windows",
        "rewasd",
        "vjoy",
        "virtual xinput",
        "virtual xbox",
        "xbox 360 for windows (virtual",
        "scpvbus",
    };
    for (size_t i = 0; i < sizeof(kMarkers) / sizeof(kMarkers[0]); i++) {
        if (ascii_contains_icase(name, kMarkers[i]))
            return true;
    }
    return false;
}

void IN_Pad_HandoverReset(in_pad_handover_state_t *state, uint32_t active_id, bool active_is_virtual)
{
    if (!state)
        return;
    state->active_id = active_id;
    state->active_is_virtual = active_is_virtual;
    state->last_physical_input_ms = 0;
}

bool IN_Pad_EvaluateHandover(in_pad_handover_state_t *state,
                             const in_pad_handover_candidate_t *cand,
                             bool auto_handover_enabled,
                             bool *out_twin_ignored)
{
    if (out_twin_ignored)
        *out_twin_ignored = false;
    if (!state || !cand || cand->instance_id == 0)
        return false;

    bool cand_virtual = cand->is_virtual_twin || IN_Pad_IsVirtualRemapperName(cand->name);
    float trig = clamp_f(IN_FiniteOr(cand->max_trigger, 0.0f), 0.0f, 1.0f);
    float stick = clamp_f(IN_FiniteOr(cand->max_stick, 0.0f), 0.0f, 1.0f);
    bool meaningful = cand->has_button_press ||
                      (trig >= IN_PAD_HANDOVER_AXIS_THRESHOLD) ||
                      (stick >= IN_PAD_HANDOVER_AXIS_THRESHOLD);

    if (!meaningful)
        return false;

    /* Update physical-pad heartbeat whenever a non-virtual controller sends meaningful input */
    if (!cand_virtual) {
        if (cand->instance_id == state->active_id) {
            state->last_physical_input_ms = cand->timestamp_ms;
            return false;
        }
    }

    if (cand->instance_id == state->active_id)
        return false;

    /* Virtual-twin remapper guard: when an active physical pad has received input
     * recently (Steam Input / DS4Windows / ViGEm echoing XInput alongside HID),
     * ignore the mirrored virtual controller instead of ping-ponging focus. */
    if (cand_virtual && state->active_id != 0 && !state->active_is_virtual) {
        if (state->last_physical_input_ms == 0 ||
            (cand->timestamp_ms >= state->last_physical_input_ms &&
             (cand->timestamp_ms - state->last_physical_input_ms) <= IN_PAD_TWIN_GUARD_WINDOW_MS)) {
            state->twin_echoes_ignored++;
            if (out_twin_ignored)
                *out_twin_ignored = true;
            return false;
        }
    }

    if (!auto_handover_enabled)
        return false;

    state->active_id = cand->instance_id;
    state->active_is_virtual = cand_virtual;
    if (!cand_virtual)
        state->last_physical_input_ms = cand->timestamp_ms;
    state->handover_count++;
    return true;
}

bool IN_Pad_ShouldAutoPauseOnDisconnect(bool disconnect_pause_enabled,
                                        bool in_active_game,
                                        bool is_singleplayer,
                                        bool demo_playback,
                                        bool already_paused,
                                        bool in_menu_or_console,
                                        bool disconnected_was_active)
{
    if (!disconnect_pause_enabled || !disconnected_was_active)
        return false;
    if (!in_active_game || !is_singleplayer || demo_playback)
        return false;
    if (already_paused || in_menu_or_console)
        return false;
    return true;
}

bool IN_Pad_UpdateBatteryNotice(in_battery_notice_state_t *state,
                                bool on_battery,
                                int percent)
{
    if (!state)
        return false;

    state->last_percent = percent;
    if (!on_battery || percent < 0) {
        state->low_warning_active = false;
        state->notified_current_cycle = false;
        return false;
    }

    if (percent >= 25) {
        state->low_warning_active = false;
        state->notified_current_cycle = false;
        return false;
    }

    if (percent <= 15) {
        state->low_warning_active = true;
        if (!state->notified_current_cycle) {
            state->notified_current_cycle = true;
            return true; /* edge trigger: emit HUD notification once */
        }
    }
    return false;
}
