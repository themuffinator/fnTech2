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

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
===============================================================================
SHARED PURE INPUT POLICY, MATH, PARSING & UNICODE HELPERS

Every helper in this module is pure, deterministic, side-effect-free, and
independent of engine globals so every input backend (Win32, SDL3, X11,
Wayland, Gamepad) and unit tests share one authoritative contract.
===============================================================================
*/

#define IN_COMMAND_GEN_PREFIX   "fnt2-gen:"
#define IN_VIEW_FILTER_MAX_SAMPLES  64

typedef enum {
    IN_POINTER_GAMEPLAY = 0,
    IN_POINTER_CONSOLE,
    IN_POINTER_MENU,
} in_pointer_owner_t;

typedef struct {
    unsigned    key_dest;
    unsigned    console_mask;
    unsigned    menu_mask;
    bool        console_uses_absolute_pointer;
} in_pointer_owner_inputs_t;

typedef struct {
    in_pointer_owner_t  owner;
    bool                fullscreen;
    bool                focused;
    bool                minimized;
    bool                headless;
    bool                nograb;
    bool                relative_available;
    bool                menu_hides_system_cursor;
    bool                pointer_in_window;
} in_pointer_mode_inputs_t;

typedef struct {
    bool        drive_input;
    bool        report_absolute;
    bool        relative_motion;
    bool        confine_to_window;
    bool        show_system_cursor;
    bool        recenter_pointer;
} in_pointer_mode_t;

typedef struct {
    int         x;
    int         y;
} in_pointer_pos_t;

typedef struct {
    bool        tagged;
    bool        valid;
    unsigned    value;
} in_generation_tag_t;

typedef enum {
    IN_ACCEL_STYLE_CLASSIC = 0, // Classic Q2 / Q2PRO compatibility
    IN_ACCEL_STYLE_POWER   = 1, // Rate-based power curve with offset
    IN_ACCEL_STYLE_CPI     = 2, // fnTech3 / Quake Live CPI + signed power accel
} in_mouse_accel_style_t;

typedef struct {
    int         style;              // in_mouse_accel_style_t
    float       sensitivity;
    float       acceleration;       // m_accel (style 0) or cl_mouseAccel (style 1/2)
    float       accel_offset;       // cl_mouseAccelOffset
    float       accel_power;        // cl_mouseAccelPower
    float       sensitivity_cap;    // cl_mouseSensCap (0 = uncapped)
    float       counts_per_inch;    // m_cpi (0 = raw counts)
    float       fov_scale;          // autosens factor (1.0f when disabled)
    int         frame_msec;
} in_mouse_params_t;

typedef struct {
    float       x;
    float       y;
    float       rate;
    float       effective_sensitivity;
    bool        cpi_enabled;
} in_mouse_result_t;

typedef struct {
    float       pitch;
    float       yaw;
} in_view_angles_t;

typedef struct {
    in_view_angles_t    history[IN_VIEW_FILTER_MAX_SAMPLES];
    int                 history_count;
    int                 history_index;
    int                 window_size;
    in_view_angles_t    unfiltered;
    in_view_angles_t    last_visible;
    bool                initialized;
    bool                in_frame;
} in_view_angle_filter_t;

typedef struct {
    float       x;
    float       y;
    float       magnitude;
} in_stick_vec_t;

typedef struct {
    uint8_t     bytes[4];
    size_t      size;
} in_utf8_encoded_t;

typedef struct {
    uint32_t    codepoint;
    size_t      size;
    bool        valid;
} in_utf8_decoded_t;

typedef struct {
    uint16_t    pending_high_surrogate;
} in_utf16_decoder_t;

// Pointer ownership & presentation policy
in_pointer_owner_t IN_ResolvePointerOwner(in_pointer_owner_inputs_t inputs);
bool IN_PointerOwnerReportsAbsolute(in_pointer_owner_t owner);
in_pointer_mode_t IN_ResolvePointerMode(in_pointer_mode_inputs_t inputs);
bool IN_PointerModeEqual(in_pointer_mode_t a, in_pointer_mode_t b);

// Overflow-safe unclamped pointer projection and bounds checks
bool IN_PointerInBounds(int x, int y, int width, int height);
bool IN_FloatPointerInBounds(float x, float y, float width, float height);
in_pointer_pos_t IN_ProjectPointerToDrawable(
    int host_x, int host_y,
    int host_width, int host_height,
    int drawable_width, int drawable_height);
in_pointer_pos_t IN_ProjectFloatPointerToDrawable(
    float host_x, float host_y,
    int host_width, int host_height,
    int drawable_width, int drawable_height);

// Finite and saturating numeric helpers
float IN_FiniteOr(float value, float fallback);
double IN_FiniteOrDouble(double value, double fallback);
int IN_SaturatingAddInt(int a, int b);
unsigned IN_SaturatingAddUnsigned(unsigned a, unsigned b);
int IN_TruncateFiniteFloatToInt(float value);
float IN_FiniteAngleForShort(float angle);

// Checked, locale-independent input command parsing & generation tags
bool IN_IsCanonicalCommandSegment(const char *segment, const char *command);
bool IN_ParseSignedInputArg(const char *text, int *out_value);
bool IN_ParseUnsignedInputArg(const char *text, unsigned *out_value);
unsigned IN_BoundedElapsedMs(unsigned start_ms, unsigned end_ms, unsigned max_elapsed_ms);
in_generation_tag_t IN_ParseGenerationTag(const char *text);
bool IN_RemoveHeldInputSource(int sources[2], int key);

// Mouse acceleration, CPI scaling, and view-angle moving-average filter
float IN_MouseCpiAxisMultiplier(float counts_per_inch);
in_mouse_result_t IN_TransformMouseMotion(float raw_x, float raw_y, const in_mouse_params_t *params);

void IN_ViewFilter_Init(in_view_angle_filter_t *filter);
void IN_ViewFilter_Reset(in_view_angle_filter_t *filter, in_view_angles_t current);
void IN_ViewFilter_Synchronize(in_view_angle_filter_t *filter, in_view_angles_t current);
in_view_angles_t IN_ViewFilter_Begin(in_view_angle_filter_t *filter, in_view_angles_t current, int requested_samples);
in_view_angles_t IN_ViewFilter_End(in_view_angle_filter_t *filter, in_view_angles_t updated);

// Gamepad / joystick stick shaping & axis prioritization
float IN_NormalizeSignedAxis16(int16_t raw_axis);
in_stick_vec_t IN_ShapeRadialStick(float raw_x, float raw_y, float deadzone, float response_curve);
float IN_ShapeTrigger(float raw_value, float deadzone);
int IN_StrongerJoystickAxis(int a, int b);

// Physical modifier-family aggregation (left/right side -> logical modifier)
typedef struct {
    unsigned    left_down;
    unsigned    right_down;
} in_modifier_pair_t;

// Returns +1 if logical modifier just went down, -1 if it just went up, 0 otherwise.
int IN_ModifierPair_Update(in_modifier_pair_t *pair, bool is_right, bool down);
bool IN_ModifierPair_IsDown(const in_modifier_pair_t *pair);
void IN_ModifierPair_Reset(in_modifier_pair_t *pair);

// Strict UTF-8 / UTF-16 helpers
in_utf8_encoded_t IN_EncodeUtf8(uint32_t codepoint);
in_utf8_decoded_t IN_DecodeUtf8(const uint8_t *bytes, size_t length);
void IN_Utf16Decoder_Reset(in_utf16_decoder_t *decoder);
bool IN_Utf16Decoder_Consume(in_utf16_decoder_t *decoder, uint16_t unit, uint32_t *out_codepoint);

// Opt-in cl_autohop jump queueing & single-player/PvE controller aim assist (#91)
bool IN_AutoHop_ShouldEmitJump(bool enabled, bool jump_held, bool policy_allowed,
                               bool onground, bool inwater, bool prev_emitted);

typedef struct {
    float   strength;           // [0..1] (0 = disabled)
    bool    allowed_in_session; // true in single-player / PvE; false in competitive MP
    bool    has_target;
    bool    stick_moving;       // true when player is actively deflecting right stick
    float   target_yaw_err_deg;   // signed yaw error (+left / -right) to target center
    float   target_pitch_err_deg; // signed pitch error (+down / -up) to target center
    float   target_dist;        // world distance to target
    float   cone_deg;           // outer assist cone half-angle (default 8.0 deg)
    float   dt_sec;
} in_aim_assist_input_t;

typedef struct {
    float   slowdown_factor;    // [0.45..1.0] multiplier on stick turn speed
    float   delta_yaw_deg;      // gentle rotational magnetism yaw nudge
    float   delta_pitch_deg;    // gentle rotational magnetism pitch nudge
    bool    engaged;
} in_aim_assist_output_t;

void IN_AimAssist_Compute(const in_aim_assist_input_t *in, in_aim_assist_output_t *out);

/* Compute Q1 jump button & underwater swim-up velocity from combined keyboard/gamepad jump (#104).
 * Fixes gamepad BUTTON_JUMP omitting upward swim velocity; opt-in cl_smartjump (default 0)
 * suppresses Q1_BUTTON_JUMP while submerged so vanilla QuakeC doesn't clamp swim speed to 100. */
void IN_Q1_ComputeJumpSwim(bool jump_held,
                           bool inwater,
                           bool smartjump_enabled,
                           float upspeed,
                           bool *out_want_jump_btn,
                           float *out_up_delta);

#ifdef __cplusplus
}
#endif
