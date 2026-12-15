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
#include <stdint.h>

typedef struct {
    bool        active;
    float       move_forward;       // [-1, +1], +1 = forward
    float       move_side;          // [-1, +1], +1 = right
    float       look_yaw;           // [-1, +1] (+ boost), +1 = right
    float       look_pitch;         // [-1, +1] (+ boost), +1 = down (before invert_pitch)
    float       direct_yaw_deg;     // Direct incremental degrees (+ = right): gyro + Flick Stick + smooth turn
    float       direct_pitch_deg;   // Direct incremental degrees (+ = down): gyro + horizon reset
    float       wheel_x;            // [-1, +1], +1 = right
    float       wheel_y;            // [-1, +1], +1 = down
    bool        wheel_active;
    bool        invert_pitch;
    bool        gyro_active;
    float       yaw_speed;          // degrees per second at full deflection
    float       pitch_speed;        // degrees per second at full deflection
} in_gamepad_sample_t;

typedef struct {
    bool        connected;
    int         connected_count;
    int         active_index;
    char        active_name[128];
    char        prompt_family[24];  // "xbox", "playstation", "nintendo", "deck"
    char        battery_label[32];  // "85%", "Charging (60%)", "Wired", "Unknown"
    bool        has_gyro;
    bool        has_accel;
    bool        has_trigger_rumble;
    bool        has_led;
    bool        gyro_active;
    bool        gyro_calibrating;
    bool        gyro_calibrated;
    float       gyro_cal_progress;  // [0..1]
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
    uint32_t    buttons_mask;       // bits 0..20 = SDL_GamepadButton, bit 21 = LT, bit 22 = RT
    float       gyro_trace[16];     // rolling recent gyro angular speed samples (deg/s)
    uint32_t    handover_count;
    uint32_t    twin_echoes_ignored;
    bool        low_battery_warning;
    float       rumble_low;
    float       rumble_high;
    float       rumble_lt;
    float       rumble_rt;
    float       rumble_dampen;
} in_gamepad_telemetry_t;

void IN_Gamepad_Init(void);
void IN_Gamepad_Shutdown(void);
void IN_Gamepad_Frame(void);
void IN_Gamepad_ResetState(void);
void IN_Gamepad_Sample(in_gamepad_sample_t *out);
void IN_Gamepad_ConsumeDirectLook(float *out_yaw_deg, float *out_pitch_deg);
void IN_Gamepad_PrintStatus(void);

// Direct haptic playback & structured combat/audio event hooks
void IN_Gamepad_Rumble(float low_freq, float high_freq, unsigned duration_ms);
void IN_Gamepad_RumbleFull(float low_freq, float high_freq,
                           float left_trigger, float right_trigger,
                           unsigned duration_ms);
void IN_Gamepad_HapticMuzzleFlash(int weapon_mz, bool silenced);
void IN_Gamepad_HapticQ1WeaponFire(int active_weapon);
void IN_Gamepad_HapticExplosion(float distance, float radius, float strength);
void IN_Gamepad_HapticDamage(float damage_amount, float right_dot);
void IN_Gamepad_HapticLanding(float intensity);
void IN_Gamepad_HapticAudioEnvelope(float low_energy, float high_energy,
                                    float attenuation_gain, unsigned duration_ms);

// Smooth yaw/horizon controls & gyro button hooks
void IN_Gamepad_SetGyroHold(bool down);
void IN_Gamepad_SetGyroRatchet(bool down);
void IN_Gamepad_ToggleGyro(void);
void IN_Gamepad_StartGyroCalibration(void);
void IN_Gamepad_QueueSmoothYaw(float delta_deg, float duration_sec);
void IN_Gamepad_QueueHorizonReset(float current_pitch_deg);

// Enumeration, prompt glyph family auto-detection, & UI telemetry
void IN_Gamepad_EnumDevices(void (*sink)(int index, const char *name, void *ctx), void *ctx);
unsigned IN_Gamepad_GetTopologyGeneration(void);
const char *IN_Gamepad_GetPromptFamily(void);
void IN_Gamepad_GetTelemetry(in_gamepad_telemetry_t *out);

// Diagnostic synthesis hooks (strictly gated by +set in_synthetic 1)
void IN_Gamepad_InjectSyntheticStick(float lx, float ly, float rx, float ry);
void IN_Gamepad_InjectSyntheticGyro(const float gyro_rads[3], const float accel_mps2[3], float dt_sec);
void IN_Gamepad_InjectSyntheticPanel(float lt, float rt, uint32_t buttons_mask, float gyro_dps, const char *family);
void IN_Gamepad_ClearSynthetic(void);

#if USE_SDL
// Forward SDL joystick/gamepad events when SDL video driver owns SDL_PollEvent.
bool IN_Gamepad_HandleSDLEvent(const void *sdl_event);
#endif
