/*
Copyright (C) 2026 fnTech2 contributors

Adapted in part from fnTech3's SDL3 joystick/gamepad lifecycle design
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

#include "client.h"
#include "client/gamepad.h"
#include "client/gamepad_motion.h"
#include "client/input_policy.h"
#include "common/game_profile.h"
#include "shared/sin_game.h"
#include "shared/kingpin_game.h"
#include "q1/q1_client.h"
#include "q1/q1_csqc.h"

#include <math.h>
#include <stdio.h>

#if USE_SDL
#include <SDL3/SDL.h>
#endif

static cvar_t *in_gamepad;
static cvar_t *in_gamepadIndex;
static cvar_t *in_gamepadAutoHandover;
static cvar_t *in_gamepadDisconnectPause;
static cvar_t *in_availableGamepads;
static cvar_t *joy_layout;
static cvar_t *joy_deadzone_left;
static cvar_t *joy_deadzone_right;
static cvar_t *joy_outer_deadzone;
static cvar_t *joy_axial_deadzone;
static cvar_t *joy_trigger_threshold;
static cvar_t *joy_response_curve;
static cvar_t *joy_yawspeed;
static cvar_t *joy_pitchspeed;
static cvar_t *joy_outer_boost;
static cvar_t *joy_outer_boost_threshold;
static cvar_t *joy_outer_boost_ramp_ms;
static cvar_t *joy_invert_pitch;
static cvar_t *joy_flick_threshold;
static cvar_t *joy_flick_time;
static cvar_t *joy_flick_smooth;
static cvar_t *joy_turn180_time;
static cvar_t *joy_gyro_mode;
static cvar_t *joy_gyro_space;
static cvar_t *joy_gyro_sens;
static cvar_t *joy_gyro_pitch_scale;
static cvar_t *joy_gyro_tightening;
static cvar_t *joy_gyro_accel;
static cvar_t *joy_gyro_invert_yaw;
static cvar_t *joy_gyro_invert_pitch;
static cvar_t *joy_gyro_autocal;
static cvar_t *joy_gyro_touchpad;
static cvar_t *joy_rumble;
static cvar_t *joy_rumble_scale;
static cvar_t *joy_trigger_rumble;
static cvar_t *joy_rumble_audio;
static cvar_t *joy_rumble_audio_scale;
static cvar_t *joy_rumble_gyro_dampen;
static cvar_t *joy_led;
static cvar_t *joy_adaptive_triggers;
static cvar_t *joy_adaptive_triggers_strength;
static cvar_t *joy_aim_assist;
static cvar_t *joy_aim_assist_cone;
static cvar_t *joy_default_binds;

typedef struct {
    int         key;
    const char  *binding;
} pad_default_bind_t;

static const pad_default_bind_t pad_default_binds[] = {
    { K_PAD0_RIGHTTRIGGER,      "+attack" },
    { K_PAD0_LEFTTRIGGER,       "+attack2" },
    { K_PAD0_SOUTH,             "+moveup" },
    { K_PAD0_EAST,              "+movedown" },
    { K_PAD0_WEST,              "+use" },
    { K_PAD0_NORTH,             "cl_weapnext" },
    { K_PAD0_LEFTSHOULDER,      "+wheel" },
    { K_PAD0_RIGHTSHOULDER,     "cl_weapnext" },
    { K_PAD0_LEFTSTICK_CLICK,   "+speed" },
    { K_PAD0_RIGHTSTICK_CLICK,  "turn180" },
    { K_PAD0_DPAD_UP,           "invuse" },
    { K_PAD0_DPAD_DOWN,         "help" },
    { K_PAD0_DPAD_LEFT,         "invprev" },
    { K_PAD0_DPAD_RIGHT,        "invnext" },
    { K_PAD0_BACK,              "score" },
    { K_PAD0_START,             "menu_main" },
    { K_PAD0_PADDLE1,           "+gyro_off" },
};

// The Controls menu's default layout must cycle items using the Blendo games'
// actual commands. Leave existing custom bindings alone on device arrival.
static const pad_default_bind_t career_pad_binds[] = {
    { K_PAD0_RIGHTTRIGGER,      "+attack" },
    { K_PAD0_LEFTTRIGGER,       "+use" },
    { K_PAD0_SOUTH,             "+moveup" },
    { K_PAD0_EAST,              "+movedown" },
    { K_PAD0_WEST,              "+use" },
    { K_PAD0_NORTH,             "weapnext" },
    { K_PAD0_LEFTSHOULDER,      "weapprev" },
    { K_PAD0_RIGHTSHOULDER,     "weapnext" },
    { K_PAD0_LEFTSTICK_CLICK,   "+speed" },
    { K_PAD0_RIGHTSTICK_CLICK,  "turn180" },
    { K_PAD0_DPAD_UP,           "volume_raise" },
    { K_PAD0_DPAD_DOWN,         "volume_lower" },
    { K_PAD0_DPAD_LEFT,         "weapprev" },
    { K_PAD0_DPAD_RIGHT,        "weapnext" },
    { K_PAD0_BACK,              "menu_game" },
    { K_PAD0_START,             "menu_main" },
    { K_PAD0_PADDLE1,           "+gyro_off" },
};

static bool IN_Gamepad_HasAnyPadBinding(void)
{
    if (Com_GameIsBlendo()) {
        for (int key = K_PAD0_FIRST; key <= K_PAD0_LAST; key++) {
            const char *binding = Key_GetBindingForKey(key);
            if (binding && *binding) return true;
        }
        return false;
    }
    for (size_t i = 0; i < q_countof(pad_default_binds); i++) {
        int found = Key_EnumBindings(K_PAD0_FIRST, pad_default_binds[i].binding);
        if (found >= K_PAD0_FIRST && found <= K_PAD0_LAST)
            return true;
    }
    return false;
}

static void IN_Gamepad_ApplyDefaultBinds(bool force)
{
    if (!force && IN_Gamepad_HasAnyPadBinding())
        return;

    const bool career = Com_GameIsBlendo();
    const pad_default_bind_t *binds = career ? career_pad_binds : pad_default_binds;
    const size_t count = career ? q_countof(career_pad_binds) : q_countof(pad_default_binds);
    for (size_t i = 0; i < count; i++) {
        Key_SetBinding(binds[i].key, binds[i].binding);
    }

    Com_Printf("Applied default gamepad bindings (PAD0_*).\n");
}

static void IN_Gamepad_BindDefaults_f(void)
{
    IN_Gamepad_ApplyDefaultBinds(true);
}

static void IN_Gamepad_RumbleTest_f(void)
{
    IN_Gamepad_RumbleFull(0.75f, 0.50f, 0.45f, 0.65f, 280);
}

static void IN_Gamepad_RumbleMotor_f(void)
{
    const char *which = (Cmd_Argc() >= 2) ? Cmd_Argv(1) : "all";
    if (!Q_stricmp(which, "low")) {
        IN_Gamepad_RumbleFull(0.85f, 0.0f, 0.0f, 0.0f, 260);
    } else if (!Q_stricmp(which, "high")) {
        IN_Gamepad_RumbleFull(0.0f, 0.85f, 0.0f, 0.0f, 260);
    } else if (!Q_stricmp(which, "lt")) {
        IN_Gamepad_RumbleFull(0.0f, 0.0f, 0.85f, 0.0f, 260);
    } else if (!Q_stricmp(which, "rt")) {
        IN_Gamepad_RumbleFull(0.0f, 0.0f, 0.0f, 0.85f, 260);
    } else {
        IN_Gamepad_RumbleFull(0.75f, 0.65f, 0.65f, 0.65f, 280);
    }
}

static void IN_Gamepad_Calibrate_f(void)
{
    IN_Gamepad_StartGyroCalibration();
}

static void IN_Gamepad_GyroToggle_f(void)
{
    IN_Gamepad_ToggleGyro();
}

static void IN_Gamepad_Preset_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: joy_preset <modern|southpaw|legacy|flickstick>\n");
        Com_Printf("Current layout: %s (%d)\n",
                   IN_StickLayout_Name(joy_layout ? (in_stick_layout_t)joy_layout->integer : IN_STICK_LAYOUT_MODERN),
                   joy_layout ? joy_layout->integer : 0);
        return;
    }

    const char *arg = Cmd_Argv(1);
    if (!Q_stricmp(arg, "modern") || !Q_stricmp(arg, "0")) {
        Cvar_SetByVar(joy_layout, "0", FROM_CODE);
        Com_Printf("Applied gamepad preset: Modern (Left Move / Right Look).\n");
    } else if (!Q_stricmp(arg, "southpaw") || !Q_stricmp(arg, "1")) {
        Cvar_SetByVar(joy_layout, "1", FROM_CODE);
        Com_Printf("Applied gamepad preset: Southpaw (Right Move / Left Look).\n");
    } else if (!Q_stricmp(arg, "legacy") || !Q_stricmp(arg, "2")) {
        Cvar_SetByVar(joy_layout, "2", FROM_CODE);
        Com_Printf("Applied gamepad preset: Legacy (Left Fwd+Turn / Right Strafe+Pitch).\n");
    } else if (!Q_stricmp(arg, "flickstick") || !Q_stricmp(arg, "flick") || !Q_stricmp(arg, "3")) {
        Cvar_SetByVar(joy_layout, "3", FROM_CODE);
        if (joy_gyro_mode && joy_gyro_mode->integer == IN_GYRO_MODE_OFF) {
            Cvar_SetByVar(joy_gyro_mode, "3", FROM_CODE); // Ratchet mode pairs naturally with Flick Stick
        }
        Com_Printf("Applied gamepad preset: Flick Stick (Right Flick + Gyro).\n");
    } else {
        Com_Printf("Unknown gamepad preset \"%s\". Expected: modern, southpaw, legacy, or flickstick.\n", arg);
    }
}

enum {
    PAD_DIR_UP = 0,
    PAD_DIR_DOWN,
    PAD_DIR_LEFT,
    PAD_DIR_RIGHT,
    PAD_DIR_COUNT
};

#define IN_MAX_OPEN_GAMEPADS 8

#if USE_SDL
typedef struct {
    SDL_JoystickID  id;
    SDL_Gamepad     *gamepad;
    SDL_Joystick    *joystick;
    char            name[128];
    bool            is_virtual_twin;
    int             list_index;
} gp_open_slot_t;
#endif

typedef struct {
    bool                        registered;
    bool                        sdl_subsystem_active;
    bool                        topology_dirty;
    unsigned                    topology_generation;
    int                         connected_count;
    int                         active_index;
    char                        active_name[128];
    char                        prompt_family[24];
    char                        battery_label[32];

#if USE_SDL
    gp_open_slot_t              slots[IN_MAX_OPEN_GAMEPADS];
    int                         slot_count;
    SDL_Gamepad                 *gamepad;
    SDL_Joystick                *joystick;
    SDL_JoystickID              active_id;
    SDL_SensorType              gyro_sensor_type;
    SDL_SensorType              accel_sensor_type;
    Uint64                      last_gyro_sensor_ns;
    Uint64                      last_accel_sensor_ns;
    float                       gyro_default_dt;
#endif

    in_pad_handover_state_t     handover;
    in_battery_notice_state_t   battery_notice;

    bool                        has_gyro;
    bool                        has_accel;
    bool                        has_trigger_rumble;
    bool                        has_led;
    bool                        touchpad_touched;

    bool                        button_state[K_PAD0_LAST - K_PAD0_FIRST + 1];
    bool                        joy_button_state[K_JOYLAST - K_JOYFIRST + 1];
    bool                        trigger_state[2];
    bool                        left_dir_state[PAD_DIR_COUNT];
    bool                        right_dir_state[PAD_DIR_COUNT];
    unsigned                    menu_repeat_next_ms[PAD_DIR_COUNT];
    unsigned                    dpad_repeat_next_ms[PAD_DIR_COUNT];

    // Motion aiming, Flick Stick, smooth turns, and haptic mixer
    in_adaptive_stick_state_t   look_stick_state;
    in_flick_stick_state_t      flick_state;
    in_smooth_turn_t            smooth_yaw;
    in_smooth_turn_t            smooth_pitch;
    in_gyro_state_t             gyro;
    in_haptic_mixer_t           haptics;

    bool                        gyro_hold_down;
    bool                        gyro_ratchet_down;
    bool                        gyro_toggled_on;
    float                       pending_gyro_yaw_deg;
    float                       pending_gyro_pitch_deg;
    float                       direct_yaw_accum;
    float                       direct_pitch_accum;
    bool                        csqc_consumed[6];

    // Frame timing & raw telemetry
    bool                        deferred_start;
    unsigned                    last_frame_ms;
    uint64_t                    last_frame_us;
    cvar_t                      *in_synthetic_cvar;
    float                       raw_lx, raw_ly;
    float                       raw_rx, raw_ry;
    float                       raw_lt, raw_rt;
    uint32_t                    buttons_mask;
    float                       gyro_trace[16];
    unsigned                    gyro_trace_pos;
    unsigned                    last_trace_ms;

    // LED throttling, DualSense adaptive triggers, & classic health-delta damage detection
    uint8_t                     last_led_rgb[3];
    bool                        led_valid;
    unsigned                    last_led_update_ms;
    bool                        is_dualsense;
    uint8_t                     last_trigger_report[IN_DUALSENSE_EFFECT_REPORT_SIZE];
    bool                        trigger_report_active;
    unsigned                    last_trigger_update_ms;
    int                         last_classic_health;
    int                         last_classic_armor;
    bool                        classic_stats_valid;
    unsigned                    last_rumble_sent_ms;
    bool                        rumble_hardware_active;

    // Diagnostic synthetic inputs (+set in_synthetic 1 only)
    bool                        synth_stick_active;
    float                       synth_lx, synth_ly;
    float                       synth_rx, synth_ry;
    bool                        synth_panel_active;
    float                       synth_lt, synth_rt;
    uint32_t                    synth_buttons_mask;
    float                       synth_gyro_dps;

    in_gamepad_sample_t         sample;
} gamepad_state_t;

static gamepad_state_t gp;

static in_gyro_params_t IN_Gamepad_BuildGyroParams(void)
{
    in_gyro_params_t p;
    memset(&p, 0, sizeof(p));
    p.space = joy_gyro_space ? joy_gyro_space->integer : IN_GYRO_SPACE_PLAYER;
    p.rws_yaw = joy_gyro_sens ? joy_gyro_sens->value : 2.0f;
    float pitch_ratio = joy_gyro_pitch_scale ? Q_clipf(joy_gyro_pitch_scale->value, 0.1f, 2.0f) : 0.75f;
    p.rws_pitch = p.rws_yaw * pitch_ratio;
    p.tightening_dps = joy_gyro_tightening ? joy_gyro_tightening->value : 0.0f;
    p.accel_mult = joy_gyro_accel ? joy_gyro_accel->value : 0.0f;
    p.accel_threshold_dps = 40.0f;
    p.accel_max_mult = 2.0f;
    p.invert_yaw = joy_gyro_invert_yaw && (joy_gyro_invert_yaw->integer != 0);
    p.invert_pitch = joy_gyro_invert_pitch && (joy_gyro_invert_pitch->integer != 0);
    p.auto_calibrate = !joy_gyro_autocal || (joy_gyro_autocal->integer != 0);
    p.fov_scale = 1.0f;
    return p;
}

static in_haptic_params_t IN_Gamepad_BuildHapticParams(void)
{
    in_haptic_params_t p;
    memset(&p, 0, sizeof(p));
    p.enabled = joy_rumble && (joy_rumble->integer != 0);
    p.master_scale = joy_rumble_scale ? joy_rumble_scale->value : 1.0f;
    p.trigger_rumble_enabled = !joy_trigger_rumble || (joy_trigger_rumble->integer != 0);
    p.audio_fallback_enabled = !joy_rumble_audio || (joy_rumble_audio->integer != 0);
    p.audio_scale = joy_rumble_audio_scale ? joy_rumble_audio_scale->value : 0.55f;
    p.gyro_dampen = joy_rumble_gyro_dampen ? joy_rumble_gyro_dampen->value : 0.25f;
    return p;
}

static bool IN_Gamepad_IsGyroAimingActive(void)
{
    if (!joy_gyro_mode)
        return false;

    int mode = joy_gyro_mode->integer;
    if (mode <= IN_GYRO_MODE_OFF)
        return false;

    // Auto-suppress gyro in menus, console, weapon/item wheels, or pause/disconnected states
    if (cls.state != ca_active || (cls.key_dest & (KEY_MENU | KEY_CONSOLE)) || CL_Wheel_IsOpen())
        return false;

    if (sv_paused && sv_paused->integer)
        return false;

    bool touch_active = (joy_gyro_touchpad && joy_gyro_touchpad->integer && gp.touchpad_touched);

    switch (mode) {
    case IN_GYRO_MODE_ALWAYS_ON:
        return true;
    case IN_GYRO_MODE_HOLD_ENABLE:
        return gp.gyro_hold_down || touch_active;
    case IN_GYRO_MODE_HOLD_DISABLE: // Ratchet
        return !(gp.gyro_ratchet_down || gp.gyro_hold_down || touch_active);
    case IN_GYRO_MODE_TOGGLE:
        return gp.gyro_toggled_on;
    default:
        return false;
    }
}

void IN_Gamepad_SetGyroHold(bool down)
{
    gp.gyro_hold_down = down;
}

void IN_Gamepad_SetGyroRatchet(bool down)
{
    gp.gyro_ratchet_down = down;
}

void IN_Gamepad_ToggleGyro(void)
{
    gp.gyro_toggled_on = !gp.gyro_toggled_on;
    Com_Printf("Gyro aiming %s.\n", gp.gyro_toggled_on ? "enabled" : "disabled");
}

void IN_Gamepad_StartGyroCalibration(void)
{
    IN_Gyro_StartCalibration(&gp.gyro, 1.5f);
    Com_Printf("Calibrating gyroscope (keep controller still for 1.5s)...\n");
}

void IN_Gamepad_QueueSmoothYaw(float delta_deg, float duration_sec)
{
    if (cls.state != ca_active || (cls.key_dest & (KEY_MENU | KEY_CONSOLE)) || CL_Wheel_IsOpen())
        return;
    if (duration_sec <= 0.0f) {
        duration_sec = joy_turn180_time ? Q_clipf(joy_turn180_time->value, 0.03f, 0.60f) : 0.18f;
    }
    IN_SmoothTurn_Start(&gp.smooth_yaw, delta_deg, duration_sec);
}

void IN_Gamepad_QueueHorizonReset(float current_pitch_deg)
{
    if (cls.state != ca_active || (cls.key_dest & (KEY_MENU | KEY_CONSOLE)) || CL_Wheel_IsOpen())
        return;
    // Rotate pitch smoothly back to 0 (level horizon)
    IN_SmoothTurn_Start(&gp.smooth_pitch, -current_pitch_deg, 0.12f);
}

static void IN_Gamepad_PushHapticInternal(
    in_haptic_event_type_t type,
    float low_freq, float high_freq,
    float left_trig, float right_trig,
    unsigned duration_ms)
{
    if (!joy_rumble || !joy_rumble->integer)
        return;

    bool synthetic_allowed = false;
    cvar_t *synth = Cvar_FindVar("in_synthetic");
    if (synth && synth->integer)
        synthetic_allowed = true;

    if (Com_IsHeadless() && !synthetic_allowed)
        return;

    if (type != IN_HAPTIC_EVENT_TEST && cls.active != ACT_ACTIVATED && !synthetic_allowed)
        return;

    IN_Haptic_Push(&gp.haptics, type, low_freq, high_freq, left_trig, right_trig, duration_ms);
}

void IN_Gamepad_Rumble(float low_freq, float high_freq, unsigned duration_ms)
{
    IN_Gamepad_PushHapticInternal(IN_HAPTIC_EVENT_TEST, low_freq, high_freq, 0.0f, 0.0f, duration_ms);
}

void IN_Gamepad_RumbleFull(float low_freq, float high_freq,
                           float left_trigger, float right_trigger,
                           unsigned duration_ms)
{
    IN_Gamepad_PushHapticInternal(IN_HAPTIC_EVENT_TEST, low_freq, high_freq,
                                  left_trigger, right_trigger, duration_ms);
}

void IN_Gamepad_HapticMuzzleFlash(int weapon_mz, bool silenced)
{
    if (cls.key_dest & (KEY_MENU | KEY_CONSOLE))
        return;

    float s = silenced ? 0.55f : 1.0f;
    float low = 0.0f, high = 0.0f, lt = 0.0f, rt = 0.0f;
    unsigned ms = 90;

    switch (weapon_mz) {
    case MZ_BLASTER:
    case MZ_BLASTER2:
        low = 0.22f; high = 0.35f; rt = 0.38f; ms = 75;
        break;
    case MZ_MACHINEGUN:
        low = 0.25f; high = 0.45f; rt = 0.42f; ms = 70;
        break;
    case MZ_CHAINGUN1:
        low = 0.30f; high = 0.50f; rt = 0.48f; ms = 75;
        break;
    case MZ_CHAINGUN2:
        low = 0.40f; high = 0.62f; rt = 0.58f; ms = 85;
        break;
    case MZ_CHAINGUN3:
        low = 0.50f; high = 0.75f; rt = 0.68f; ms = 95;
        break;
    case MZ_SHOTGUN:
    case MZ_SHOTGUN2:
        low = 0.65f; high = 0.50f; rt = 0.72f; ms = 140;
        break;
    case MZ_SSHOTGUN:
        low = 0.85f; high = 0.62f; lt = 0.25f; rt = 0.88f; ms = 180;
        break;
    case MZ_HYPERBLASTER:
    case MZ_BLUEHYPERBLASTER:
    case MZ_ETF_RIFLE:
        low = 0.28f; high = 0.55f; rt = 0.45f; ms = 70;
        break;
    case MZ_GRENADE:
    case MZ_PROX:
        low = 0.60f; high = 0.30f; rt = 0.65f; ms = 150;
        break;
    case MZ_ROCKET:
    case MZ_PHALANX:
    case MZ_PHALANX2:
        low = 0.78f; high = 0.45f; lt = 0.20f; rt = 0.80f; ms = 175;
        break;
    case MZ_RAILGUN:
        low = 0.88f; high = 0.80f; lt = 0.30f; rt = 0.92f; ms = 220;
        break;
    case MZ_BFG:
        low = 0.45f; high = 0.65f; lt = 0.35f; rt = 0.55f; ms = 180;
        break;
    case MZ_BFG2:
        low = 0.98f; high = 0.85f; lt = 0.65f; rt = 0.95f; ms = 320;
        break;
    case MZ_IONRIPPER:
        low = 0.38f; high = 0.52f; rt = 0.50f; ms = 95;
        break;
    case MZ_HEATBEAM:
        low = 0.32f; high = 0.58f; rt = 0.42f; ms = 90;
        break;
    case MZ_TRACKER:
        low = 0.55f; high = 0.42f; rt = 0.58f; ms = 130;
        break;
    case MZ_NUKE1:
    case MZ_NUKE2:
    case MZ_NUKE4:
    case MZ_NUKE8:
        low = 0.70f; high = 0.55f; lt = 0.40f; rt = 0.40f; ms = 180;
        break;
    default:
        return;
    }

    IN_Gamepad_PushHapticInternal(IN_HAPTIC_EVENT_MUZZLE, low * s, high * s, lt * s, rt * s, ms);
}

void IN_Gamepad_HapticQ1WeaponFire(int active_weapon)
{
    float low = 0.25f, high = 0.45f, rt = 0.40f;
    unsigned dur = 70u;

    if (active_weapon == Q1_IT_AXE) {
        low = 0.14f; high = 0.28f; rt = 0.18f; dur = 50u;
    } else if (active_weapon == Q1_IT_SHOTGUN) {
        low = 0.42f; high = 0.60f; rt = 0.65f; dur = 85u;
    } else if (active_weapon == Q1_IT_SUPER_SHOTGUN) {
        low = 0.68f; high = 0.85f; rt = 0.90f; dur = 125u;
    } else if (active_weapon == Q1_IT_NAILGUN || active_weapon == Q1_IT_SUPER_NAILGUN) {
        low = 0.22f; high = 0.55f; rt = 0.48f; dur = 50u;
    } else if (active_weapon == Q1_IT_GRENADE_LAUNCHER) {
        low = 0.58f; high = 0.52f; rt = 0.78f; dur = 115u;
    } else if (active_weapon == Q1_IT_ROCKET_LAUNCHER) {
        low = 0.82f; high = 0.75f; rt = 0.95f; dur = 150u;
    } else if (active_weapon == Q1_IT_LIGHTNING) {
        low = 0.35f; high = 0.80f; rt = 0.60f; dur = 65u;
    }
    IN_Gamepad_PushHapticInternal(IN_HAPTIC_EVENT_MUZZLE, low, high, 0.0f, rt, dur);
}

void IN_Gamepad_HapticExplosion(float distance, float radius, float strength)
{
    if (cls.key_dest & (KEY_MENU | KEY_CONSOLE))
        return;

    if (radius <= 1.0f)
        radius = 640.0f;
    if (distance < 0.0f || distance >= radius)
        return;

    float atten = 1.0f - (distance / radius);
    atten = atten * atten; // quadratic distance falloff
    float k = Q_clipf(atten * IN_FiniteOr(strength, 1.0f), 0.0f, 1.0f);
    if (k < 0.06f)
        return;

    unsigned ms = (unsigned)(140.0f + 280.0f * k);
    IN_Gamepad_PushHapticInternal(IN_HAPTIC_EVENT_EXPLOSION,
                                  0.95f * k, 0.55f * k,
                                  0.45f * k, 0.45f * k, ms);
}

void IN_Gamepad_HapticDamage(float damage_amount, float right_dot)
{
    if (cls.key_dest & (KEY_MENU | KEY_CONSOLE))
        return;

    float low = 0.0f, high = 0.0f, lt = 0.0f, rt = 0.0f;
    unsigned ms = 120;
    IN_Haptic_ComputeDirectionalDamage(damage_amount, right_dot, &low, &high, &lt, &rt, &ms);
    IN_Gamepad_PushHapticInternal(IN_HAPTIC_EVENT_DAMAGE, low, high, lt, rt, ms);
}

void IN_Gamepad_HapticLanding(float intensity)
{
    if (cls.key_dest & (KEY_MENU | KEY_CONSOLE))
        return;

    float k = Q_clipf(IN_FiniteOr(intensity, 0.35f), 0.10f, 1.0f);
    unsigned ms = (unsigned)(70.0f + 130.0f * k);
    IN_Gamepad_PushHapticInternal(IN_HAPTIC_EVENT_LANDING, 0.72f * k, 0.22f * k,
                                  0.25f * k, 0.25f * k, ms);
}

void IN_Gamepad_HapticAudioEnvelope(float low_energy, float high_energy,
                                    float attenuation_gain, unsigned duration_ms)
{
    if (cls.state != ca_active || (cls.key_dest & (KEY_MENU | KEY_CONSOLE)))
        return;
    if (!joy_rumble || !joy_rumble->integer)
        return;
    if (joy_rumble_audio && !joy_rumble_audio->integer)
        return;

    float gain = Q_clipf(IN_FiniteOr(attenuation_gain, 0.0f), 0.0f, 1.0f);
    if (gain < 0.12f)
        return;

    float lo = Q_clipf(low_energy * gain, 0.0f, 1.0f);
    float hi = Q_clipf(high_energy * gain, 0.0f, 1.0f);
    if (lo < 0.05f && hi < 0.08f)
        return;

    IN_Gamepad_PushHapticInternal(IN_HAPTIC_EVENT_AUDIO, lo, hi, lo * 0.25f, lo * 0.25f, duration_ms);
}

void IN_Gamepad_InjectSyntheticStick(float lx, float ly, float rx, float ry)
{
    gp.synth_stick_active = true;
    gp.synth_lx = Q_clipf(IN_FiniteOr(lx, 0.0f), -1.0f, 1.0f);
    gp.synth_ly = Q_clipf(IN_FiniteOr(ly, 0.0f), -1.0f, 1.0f);
    gp.synth_rx = Q_clipf(IN_FiniteOr(rx, 0.0f), -1.0f, 1.0f);
    gp.synth_ry = Q_clipf(IN_FiniteOr(ry, 0.0f), -1.0f, 1.0f);
}

void IN_Gamepad_InjectSyntheticGyro(const float gyro_rads[3], const float accel_mps2[3], float dt_sec)
{
    if (accel_mps2) {
        IN_Gyro_UpdateAccel(&gp.gyro, accel_mps2, dt_sec);
    }
    if (gyro_rads) {
        in_gyro_params_t params = IN_Gamepad_BuildGyroParams();
        bool active = IN_Gamepad_IsGyroAimingActive();
        in_gyro_output_t out = IN_Gyro_UpdateSample(&gp.gyro, gyro_rads, dt_sec, active, &params);
        if (active) {
            gp.pending_gyro_yaw_deg += out.yaw_right_deg;
            gp.pending_gyro_pitch_deg += out.pitch_down_deg;
        }
    }
}

void IN_Gamepad_InjectSyntheticPanel(float lt, float rt, uint32_t buttons_mask, float gyro_dps, const char *family)
{
    gp.synth_panel_active = true;
    gp.synth_lt = Q_clipf(IN_FiniteOr(lt, 0.0f), 0.0f, 1.0f);
    gp.synth_rt = Q_clipf(IN_FiniteOr(rt, 0.0f), 0.0f, 1.0f);
    gp.synth_buttons_mask = buttons_mask;
    gp.synth_gyro_dps = Q_clipf(IN_FiniteOr(gyro_dps, 0.0f), 0.0f, 300.0f);
    gp.raw_lt = gp.synth_lt;
    gp.raw_rt = gp.synth_rt;
    gp.buttons_mask = buttons_mask;
    if (family && family[0]) {
        Q_strlcpy(gp.prompt_family, family, sizeof(gp.prompt_family));
    }
    if (!gp.active_name[0]) {
        Q_strlcpy(gp.active_name, "Synthetic Test Controller", sizeof(gp.active_name));
    }
    Q_strlcpy(gp.battery_label, "82%", sizeof(gp.battery_label));
    gp.has_gyro = true;
    gp.has_trigger_rumble = true;
    for (int i = 0; i < 16; i++) {
        float wave = 0.35f + 0.65f * fabsf(sinf((float)i * 0.55f + 0.4f));
        gp.gyro_trace[i] = gp.synth_gyro_dps * wave;
    }
    gp.gyro.last_yaw_dps = gp.synth_gyro_dps * 0.7f;
    gp.gyro.last_pitch_dps = -gp.synth_gyro_dps * 0.35f;
}

void IN_Gamepad_ClearSynthetic(void)
{
    gp.synth_stick_active = false;
    gp.synth_lx = gp.synth_ly = 0.0f;
    gp.synth_rx = gp.synth_ry = 0.0f;
    gp.synth_panel_active = false;
    gp.synth_lt = gp.synth_rt = 0.0f;
    gp.synth_buttons_mask = 0;
    gp.synth_gyro_dps = 0.0f;
    gp.pending_gyro_yaw_deg = 0.0f;
    gp.pending_gyro_pitch_deg = 0.0f;
}

static void IN_Gamepad_RegisterCvarsAndCmds(void)
{
    if (!gp.registered) {
        Cmd_AddCommand("joy_bind_defaults", IN_Gamepad_BindDefaults_f);
        Cmd_AddCommand("joy_rumble_test", IN_Gamepad_RumbleTest_f);
        Cmd_AddCommand("joy_rumble_motor", IN_Gamepad_RumbleMotor_f);
        Cmd_AddCommand("joy_gyro_calibrate", IN_Gamepad_Calibrate_f);
        Cmd_AddCommand("joy_gyro_toggle", IN_Gamepad_GyroToggle_f);
        Cmd_AddCommand("joy_preset", IN_Gamepad_Preset_f);
        gp.registered = true;
    }

#if USE_SDL
    in_gamepad = Cvar_Get("in_gamepad", "1", CVAR_ARCHIVE);
#else
    in_gamepad = Cvar_Get("in_gamepad", "0", CVAR_ARCHIVE);
#endif
    in_gamepadIndex = Cvar_Get("in_gamepadIndex", "0", CVAR_ARCHIVE);
    in_gamepadAutoHandover = Cvar_Get("in_gamepadAutoHandover", "1", CVAR_ARCHIVE);
    in_gamepadDisconnectPause = Cvar_Get("in_gamepadDisconnectPause", "1", CVAR_ARCHIVE);
    in_availableGamepads = Cvar_Get("in_availableGamepads", "", CVAR_ROM);

    joy_layout = Cvar_Get("joy_layout", "0", CVAR_ARCHIVE);
    joy_deadzone_left = Cvar_Get("joy_deadzone_left", "0.15", CVAR_ARCHIVE);
    joy_deadzone_right = Cvar_Get("joy_deadzone_right", "0.15", CVAR_ARCHIVE);
    joy_outer_deadzone = Cvar_Get("joy_outer_deadzone", "0.05", CVAR_ARCHIVE);
    joy_axial_deadzone = Cvar_Get("joy_axial_deadzone", "0.0", CVAR_ARCHIVE);
    joy_trigger_threshold = Cvar_Get("joy_trigger_threshold", "0.25", CVAR_ARCHIVE);
    joy_response_curve = Cvar_Get("joy_response_curve", "1.7", CVAR_ARCHIVE);
    joy_yawspeed = Cvar_Get("joy_yawspeed", "220", CVAR_ARCHIVE);
    joy_pitchspeed = Cvar_Get("joy_pitchspeed", "160", CVAR_ARCHIVE);
    joy_outer_boost = Cvar_Get("joy_outer_boost", "1.6", CVAR_ARCHIVE);
    joy_outer_boost_threshold = Cvar_Get("joy_outer_boost_threshold", "0.85", CVAR_ARCHIVE);
    joy_outer_boost_ramp_ms = Cvar_Get("joy_outer_boost_ramp_ms", "180", CVAR_ARCHIVE);
    joy_invert_pitch = Cvar_Get("joy_invert_pitch", "0", CVAR_ARCHIVE);

    joy_flick_threshold = Cvar_Get("joy_flick_threshold", "0.70", CVAR_ARCHIVE);
    joy_flick_time = Cvar_Get("joy_flick_time", "0.10", CVAR_ARCHIVE);
    joy_flick_smooth = Cvar_Get("joy_flick_smooth", "0.02", CVAR_ARCHIVE);
    joy_turn180_time = Cvar_Get("joy_turn180_time", "0.18", CVAR_ARCHIVE);

    joy_gyro_mode = Cvar_Get("joy_gyro_mode", "0", CVAR_ARCHIVE);
    joy_gyro_space = Cvar_Get("joy_gyro_space", "0", CVAR_ARCHIVE);
    joy_gyro_sens = Cvar_Get("joy_gyro_sens", "2.0", CVAR_ARCHIVE);
    joy_gyro_pitch_scale = Cvar_Get("joy_gyro_pitch_scale", "0.75", CVAR_ARCHIVE);
    joy_gyro_tightening = Cvar_Get("joy_gyro_tightening", "0.0", CVAR_ARCHIVE);
    joy_gyro_accel = Cvar_Get("joy_gyro_accel", "0.0", CVAR_ARCHIVE);
    joy_gyro_invert_yaw = Cvar_Get("joy_gyro_invert_yaw", "0", CVAR_ARCHIVE);
    joy_gyro_invert_pitch = Cvar_Get("joy_gyro_invert_pitch", "0", CVAR_ARCHIVE);
    joy_gyro_autocal = Cvar_Get("joy_gyro_autocal", "1", CVAR_ARCHIVE);
    joy_gyro_touchpad = Cvar_Get("joy_gyro_touchpad", "1", CVAR_ARCHIVE);

    joy_rumble = Cvar_Get("joy_rumble", "1", CVAR_ARCHIVE);
    joy_rumble_scale = Cvar_Get("joy_rumble_scale", "1.0", CVAR_ARCHIVE);
    joy_trigger_rumble = Cvar_Get("joy_trigger_rumble", "1", CVAR_ARCHIVE);
    joy_rumble_audio = Cvar_Get("joy_rumble_audio", "1", CVAR_ARCHIVE);
    joy_rumble_audio_scale = Cvar_Get("joy_rumble_audio_scale", "0.55", CVAR_ARCHIVE);
    joy_rumble_gyro_dampen = Cvar_Get("joy_rumble_gyro_dampen", "0.25", CVAR_ARCHIVE);
    joy_led = Cvar_Get("joy_led", "1", CVAR_ARCHIVE);
    joy_adaptive_triggers = Cvar_Get("joy_adaptive_triggers", "0", CVAR_ARCHIVE);
    joy_adaptive_triggers_strength = Cvar_Get("joy_adaptive_triggers_strength", "0.7", CVAR_ARCHIVE);
    joy_aim_assist = Cvar_Get("joy_aim_assist", "0", CVAR_ARCHIVE);
    joy_aim_assist_cone = Cvar_Get("joy_aim_assist_cone", "8.0", CVAR_ARCHIVE);
    joy_default_binds = Cvar_Get("joy_default_binds", "1", CVAR_ARCHIVE);
}

static bool IN_Gamepad_ReadProfileHealthArmor(int *out_health, int *out_armor)
{
    /* Paintball 2 uses one-hit elimination with custom stat slots (no classic health/armor). */
    if (Com_GameIsPaintball2())
        return false;

    int health = 0;
    int armor = 0;
    if (Com_GameIsSiN()) {
        health = cl.frame.ps.stats[SIN_STAT_HEALTH];
        armor = cl.frame.ps.stats[SIN_STAT_ARMOR];
    } else if (Com_GameIsKingpin()) {
        health = cl.frame.ps.stats[KP_STAT_HEALTH];
        armor = cl.frame.ps.stats[KP_STAT_ARMOR1] +
                cl.frame.ps.stats[KP_STAT_ARMOR2] +
                cl.frame.ps.stats[KP_STAT_ARMOR3];
    } else {
        health = cl.frame.ps.stats[STAT_HEALTH];
        armor = cl.frame.ps.stats[STAT_ARMOR];
    }

    if (out_health)
        *out_health = health;
    if (out_armor)
        *out_armor = armor;
    return true;
}

static void IN_Gamepad_UpdateClassicHealthHaptics(void)
{
    if (cls.state != ca_active || !cl.frame.valid || Com_GameUsesQ1Runtime()) {
        gp.classic_stats_valid = false;
        return;
    }

    // Rerelease uses explicit Q2P_SVC_DAMAGE directional packets; avoid double-triggering.
    if (cl.game_api == Q2PROTO_GAME_RERELEASE) {
        gp.classic_stats_valid = false;
        return;
    }

    int health = 0;
    int armor = 0;
    if (!IN_Gamepad_ReadProfileHealthArmor(&health, &armor)) {
        gp.classic_stats_valid = false;
        return;
    }
    if (!gp.classic_stats_valid) {
        gp.last_classic_health = health;
        gp.last_classic_armor = armor;
        gp.classic_stats_valid = true;
        return;
    }

    int dh = (health < gp.last_classic_health) ? (gp.last_classic_health - health) : 0;
    int da = (armor < gp.last_classic_armor) ? (gp.last_classic_armor - armor) : 0;
    gp.last_classic_health = health;
    gp.last_classic_armor = armor;

    int total_loss = dh + da;
    if (total_loss > 0 && total_loss <= 200) {
        IN_Gamepad_HapticDamage((float)total_loss, 0.0f);
    }
}

static void IN_Gamepad_BuildSampleFromAxes(float raw_lx, float raw_ly, float raw_rx, float raw_ry, float dt_sec, bool device_present)
{
    gp.raw_lx = raw_lx;
    gp.raw_ly = raw_ly;
    gp.raw_rx = raw_rx;
    gp.raw_ry = raw_ry;

    float dz_left = joy_deadzone_left ? Q_clipf(joy_deadzone_left->value, 0.0f, 0.90f) : 0.15f;
    float dz_right = joy_deadzone_right ? Q_clipf(joy_deadzone_right->value, 0.0f, 0.90f) : 0.15f;
    float outer_dz = joy_outer_deadzone ? Q_clipf(joy_outer_deadzone->value, 0.0f, 0.40f) : 0.05f;
    float axial_dz = joy_axial_deadzone ? Q_clipf(joy_axial_deadzone->value, 0.0f, 0.40f) : 0.0f;
    float curve = joy_response_curve ? Q_clipf(joy_response_curve->value, 0.5f, 4.0f) : 1.7f;
    float boost_mult = joy_outer_boost ? Q_clipf(joy_outer_boost->value, 1.0f, 4.0f) : 1.6f;
    float boost_thresh = joy_outer_boost_threshold ? Q_clipf(joy_outer_boost_threshold->value, 0.50f, 0.99f) : 0.85f;
    float boost_ramp = joy_outer_boost_ramp_ms ? Q_clipf(joy_outer_boost_ramp_ms->value * 0.001f, 0.0f, 1.0f) : 0.18f;
    in_stick_layout_t layout = joy_layout ? (in_stick_layout_t)Q_clip(joy_layout->integer, 0, 3) : IN_STICK_LAYOUT_MODERN;

    in_adaptive_stick_params_t move_params = {
        .inner_deadzone = dz_left,
        .outer_deadzone = outer_dz,
        .axial_deadzone = axial_dz,
        .response_curve = 1.0f,
        .outer_boost_mult = 1.0f,
        .outer_boost_threshold = 1.0f,
        .outer_boost_ramp_sec = 0.0f,
    };

    in_adaptive_stick_params_t look_params = {
        .inner_deadzone = dz_right,
        .outer_deadzone = outer_dz,
        .axial_deadzone = axial_dz,
        .response_curve = curve,
        .outer_boost_mult = boost_mult,
        .outer_boost_threshold = boost_thresh,
        .outer_boost_ramp_sec = boost_ramp,
    };

    float move_fwd = 0.0f;
    float move_side = 0.0f;
    float look_yaw = 0.0f;
    float look_pitch = 0.0f;
    float wheel_x = 0.0f;
    float wheel_y = 0.0f;
    bool wheel_active = false;
    float direct_yaw = 0.0f;
    float direct_pitch = 0.0f;

    if (layout == IN_STICK_LAYOUT_SOUTHPAW) {
        move_params.inner_deadzone = dz_right;
        look_params.inner_deadzone = dz_left;
        in_adaptive_stick_out_t move_s = IN_AdaptiveStick_Update(NULL, raw_rx, raw_ry, dt_sec, &move_params);
        in_adaptive_stick_out_t look_s = IN_AdaptiveStick_Update(&gp.look_stick_state, raw_lx, raw_ly, dt_sec, &look_params);
        in_stick_vec_t wheel_s = IN_ShapeRadialStick(raw_lx, raw_ly, dz_left, 1.0f);
        move_fwd = -move_s.y;
        move_side = move_s.x;
        look_yaw = look_s.x;
        look_pitch = look_s.y;
        wheel_x = wheel_s.x;
        wheel_y = wheel_s.y;
        wheel_active = wheel_s.magnitude > 0.0f;
        IN_FlickStick_Reset(&gp.flick_state);
    } else if (layout == IN_STICK_LAYOUT_LEGACY) {
        // GoldenEye/Classic: Left stick = forward/back + yaw turn; Right stick = strafe + pitch
        in_adaptive_stick_out_t left_s = IN_AdaptiveStick_Update(&gp.look_stick_state, raw_lx, raw_ly, dt_sec, &look_params);
        in_adaptive_stick_out_t right_s = IN_AdaptiveStick_Update(NULL, raw_rx, raw_ry, dt_sec, &move_params);
        in_stick_vec_t left_lin = IN_ShapeRadialStick(raw_lx, raw_ly, dz_left, 1.0f);
        in_stick_vec_t right_lin = IN_ShapeRadialStick(raw_rx, raw_ry, dz_right, 1.0f);
        move_fwd = -left_lin.y;
        look_yaw = left_s.x;
        move_side = right_s.x;
        look_pitch = right_lin.y;
        wheel_x = right_lin.x;
        wheel_y = right_lin.y;
        wheel_active = right_lin.magnitude > 0.0f;
        IN_FlickStick_Reset(&gp.flick_state);
    } else if (layout == IN_STICK_LAYOUT_FLICK_STICK) {
        in_adaptive_stick_out_t left_s = IN_AdaptiveStick_Update(NULL, raw_lx, raw_ly, dt_sec, &move_params);
        in_stick_vec_t wheel_s = IN_ShapeRadialStick(raw_rx, raw_ry, dz_right, 1.0f);
        move_fwd = -left_s.y;
        move_side = left_s.x;
        wheel_x = wheel_s.x;
        wheel_y = wheel_s.y;
        wheel_active = wheel_s.magnitude > 0.0f;
        IN_AdaptiveStick_Reset(&gp.look_stick_state);

        if (cls.state == ca_active && !(cls.key_dest & (KEY_MENU | KEY_CONSOLE)) && !CL_Wheel_IsOpen()) {
            in_flick_stick_params_t fp = {
                .engage_threshold = joy_flick_threshold ? joy_flick_threshold->value : 0.70f,
                .release_threshold = (joy_flick_threshold ? joy_flick_threshold->value : 0.70f) - 0.15f,
                .flick_time_sec = joy_flick_time ? joy_flick_time->value : 0.10f,
                .smooth_time_sec = joy_flick_smooth ? joy_flick_smooth->value : 0.02f,
            };
            direct_yaw += IN_FlickStick_Update(&gp.flick_state, raw_rx, raw_ry, dt_sec, &fp);
        } else {
            IN_FlickStick_Reset(&gp.flick_state);
        }
    } else {
        // Modern (default): Left = Move, Right = Adaptive Look
        in_adaptive_stick_out_t left_s = IN_AdaptiveStick_Update(NULL, raw_lx, raw_ly, dt_sec, &move_params);
        in_adaptive_stick_out_t right_s = IN_AdaptiveStick_Update(&gp.look_stick_state, raw_rx, raw_ry, dt_sec, &look_params);
        in_stick_vec_t wheel_s = IN_ShapeRadialStick(raw_rx, raw_ry, dz_right, 1.0f);
        move_fwd = -left_s.y;
        move_side = left_s.x;
        look_yaw = right_s.x;
        look_pitch = right_s.y;
        wheel_x = wheel_s.x;
        wheel_y = wheel_s.y;
        wheel_active = wheel_s.magnitude > 0.0f;
        IN_FlickStick_Reset(&gp.flick_state);
    }

    // Consume queued gyro deltas + smooth 180 / horizon turns
    direct_yaw += gp.pending_gyro_yaw_deg;
    direct_pitch += gp.pending_gyro_pitch_deg;
    gp.pending_gyro_yaw_deg = 0.0f;
    gp.pending_gyro_pitch_deg = 0.0f;

    // Optional single-player / PvE controller aim assist (#91; strictly opt-in, 0 default)
    if (joy_aim_assist && joy_aim_assist->value > 0.0f &&
        !(cls.key_dest & (KEY_MENU | KEY_CONSOLE)) && !CL_Wheel_IsOpen()) {
        bool is_q1 = Com_GameUsesQ1Runtime();
        bool allowed = false;
        vec3_t vieworg, viewangles;
        VectorClear(vieworg);
        VectorClear(viewangles);

        if (is_q1 && Q1_CL_IsActive() && !q1_cls.demoplayback) {
            allowed = (q1_cl.maxclients <= 1 || q1_cl.gametype != Q1_GAME_DEATHMATCH);
            VectorCopy(q1_cl.refdef_vieworg, vieworg);
            VectorCopy(q1_cl.refdef_viewangles, viewangles);
        } else if (!is_q1 && cls.state == ca_active && cl.frame.valid && !cls.demo.playback) {
            allowed = (cl.maxclients <= 1);
            VectorCopy(cl.refdef.vieworg, vieworg);
            if (cl.frame.ps.pmove.pm_type < PM_DEAD) {
                VectorAdd(cl.viewangles, cl.frame.ps.pmove.delta_angles, viewangles);
            } else {
                VectorCopy(cl.frame.ps.viewangles, viewangles);
            }
        }

        if (allowed) {
            float cone = joy_aim_assist_cone ? Q_clipf(joy_aim_assist_cone->value, 1.0f, 25.0f) : 8.0f;
            float best_ang = cone;
            float best_yaw_err = 0.0f, best_pitch_err = 0.0f, best_dist = 0.0f;
            bool found = false;

            if (is_q1) {
                for (int i = 1; i < q1_cl.num_entities && i < q1_cl.entities_cap; i++) {
                    const q1_cl_entity_t *e = &q1_cl.entities[i];
                    if (e->msgtime != q1_cl.mtime[0] || i == q1_cl.viewentity) continue;
                    if (e->modelindex <= 1 || e->modelindex >= Q1_MAX_MODELS) continue;
                    const char *mn = q1_cl.model_names[e->modelindex];
                    if (!mn || mn[0] == '*') continue;
                    vec3_t dir;
                    VectorSubtract(e->origin, vieworg, dir);
                    dir[2] += 16.0f;
                    float dist = VectorLength(dir);
                    if (dist < 24.0f || dist > 1600.0f) continue;
                    vec3_t ang;
                    vectoangles2(dir, ang);
                    float dy = anglemod(ang[YAW] - viewangles[YAW]);
                    if (dy > 180.0f) dy -= 360.0f;
                    float dp = anglemod(ang[PITCH] - viewangles[PITCH]);
                    if (dp > 180.0f) dp -= 360.0f;
                    float err = hypotf(dy, dp);
                    if (err < best_ang) {
                        best_ang = err;
                        best_yaw_err = dy;
                        best_pitch_err = dp;
                        best_dist = dist;
                        found = true;
                    }
                }
            } else {
                for (int i = 0; i < cl.frame.numEntities; i++) {
                    const entity_state_t *es = &cl.entityStates[(cl.frame.firstEntity + i) & PARSE_ENTITIES_MASK];
                    if (es->number == cl.frame.clientNum + 1 || !es->modelindex) continue;
                    if (!(es->effects & EF_ANIM_ALL) && es->solid == 0) continue;
                    vec3_t dir;
                    VectorSubtract(es->origin, vieworg, dir);
                    dir[2] += 16.0f;
                    float dist = VectorLength(dir);
                    if (dist < 24.0f || dist > 1600.0f) continue;
                    vec3_t ang;
                    vectoangles2(dir, ang);
                    float dy = anglemod(ang[YAW] - viewangles[YAW]);
                    if (dy > 180.0f) dy -= 360.0f;
                    float dp = anglemod(ang[PITCH] - viewangles[PITCH]);
                    if (dp > 180.0f) dp -= 360.0f;
                    float err = hypotf(dy, dp);
                    if (err < best_ang) {
                        best_ang = err;
                        best_yaw_err = dy;
                        best_pitch_err = dp;
                        best_dist = dist;
                        found = true;
                    }
                }
            }

            if (found) {
                in_aim_assist_input_t aai = {
                    .strength = joy_aim_assist->value,
                    .allowed_in_session = true,
                    .has_target = true,
                    .stick_moving = (fabsf(look_yaw) > 0.02f || fabsf(look_pitch) > 0.02f),
                    .target_yaw_err_deg = best_yaw_err,
                    .target_pitch_err_deg = best_pitch_err,
                    .target_dist = best_dist,
                    .cone_deg = cone,
                    .dt_sec = dt_sec,
                };
                in_aim_assist_output_t aao;
                IN_AimAssist_Compute(&aai, &aao);
                if (aao.engaged) {
                    look_yaw *= aao.slowdown_factor;
                    look_pitch *= aao.slowdown_factor;
                    direct_yaw -= aao.delta_yaw_deg;
                    direct_pitch += aao.delta_pitch_deg;
                }
            }
        }
    }

    if (cls.state == ca_active && !(cls.key_dest & (KEY_MENU | KEY_CONSOLE)) && !CL_Wheel_IsOpen()) {
        direct_yaw += IN_SmoothTurn_Step(&gp.smooth_yaw, dt_sec);
        direct_pitch += IN_SmoothTurn_Step(&gp.smooth_pitch, dt_sec);
    } else {
        IN_SmoothTurn_Reset(&gp.smooth_yaw);
        IN_SmoothTurn_Reset(&gp.smooth_pitch);
    }

    // Accumulate direct look across sub-frame event polls; cleared strictly by
    // IN_Gamepad_ConsumeDirectLook() or IN_Gamepad_ResetState() so 500 Hz polls
    // never wipe gyro/flick-stick/smooth-turn deltas before CL_UpdateCmd reads them.
    gp.direct_yaw_accum += direct_yaw;
    gp.direct_pitch_accum += direct_pitch;

    bool any_direct = (fabsf(gp.direct_yaw_accum) > 1e-6f || fabsf(gp.direct_pitch_accum) > 1e-6f);
    gp.sample.active = device_present || gp.synth_stick_active || any_direct;
    gp.sample.move_forward = move_fwd;
    gp.sample.move_side = move_side;
    gp.sample.look_yaw = look_yaw;
    gp.sample.look_pitch = look_pitch;
    gp.sample.direct_yaw_deg = gp.direct_yaw_accum;
    gp.sample.direct_pitch_deg = gp.direct_pitch_accum;
    gp.sample.wheel_x = wheel_x;
    gp.sample.wheel_y = wheel_y;
    gp.sample.wheel_active = wheel_active;
    gp.sample.invert_pitch = joy_invert_pitch && (joy_invert_pitch->integer != 0);
    gp.sample.gyro_active = IN_Gamepad_IsGyroAimingActive();
    gp.sample.yaw_speed = joy_yawspeed ? Q_clipf(joy_yawspeed->value, 10.0f, 1000.0f) : 220.0f;
    gp.sample.pitch_speed = joy_pitchspeed ? Q_clipf(joy_pitchspeed->value, 10.0f, 1000.0f) : 160.0f;
}

#if USE_SDL

static int IN_Gamepad_MapSDLButton(SDL_GamepadButton button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH:          return K_PAD0_SOUTH;
    case SDL_GAMEPAD_BUTTON_EAST:           return K_PAD0_EAST;
    case SDL_GAMEPAD_BUTTON_WEST:           return K_PAD0_WEST;
    case SDL_GAMEPAD_BUTTON_NORTH:          return K_PAD0_NORTH;
    case SDL_GAMEPAD_BUTTON_BACK:           return K_PAD0_BACK;
    case SDL_GAMEPAD_BUTTON_GUIDE:          return K_PAD0_GUIDE;
    case SDL_GAMEPAD_BUTTON_START:          return K_PAD0_START;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK:     return K_PAD0_LEFTSTICK_CLICK;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK:    return K_PAD0_RIGHTSTICK_CLICK;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:  return K_PAD0_LEFTSHOULDER;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return K_PAD0_RIGHTSHOULDER;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:        return K_PAD0_DPAD_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:      return K_PAD0_DPAD_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:      return K_PAD0_DPAD_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:     return K_PAD0_DPAD_RIGHT;
    case SDL_GAMEPAD_BUTTON_MISC1:          return K_PAD0_MISC1;
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1:  return K_PAD0_PADDLE1;
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1:   return K_PAD0_PADDLE2;
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2:  return K_PAD0_PADDLE3;
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2:   return K_PAD0_PADDLE4;
    case SDL_GAMEPAD_BUTTON_TOUCHPAD:       return K_PAD0_TOUCHPAD;
    default:                                return -1;
    }
}

static void IN_Gamepad_EmitPadKey(int key, bool down)
{
    if (key < K_PAD0_FIRST || key > K_PAD0_LAST)
        return;

    int idx = key - K_PAD0_FIRST;
    if (gp.button_state[idx] == down)
        return;

    gp.button_state[idx] = down;
    Key_Event((unsigned)key, down, com_eventTime);
}

static void IN_Gamepad_EmitRawJoyKey(int button_index, bool down)
{
    if (button_index < 0 || button_index >= (K_JOYLAST - K_JOYFIRST + 1))
        return;

    if (gp.joy_button_state[button_index] == down)
        return;

    gp.joy_button_state[button_index] = down;
    Key_Event((unsigned)(K_JOYFIRST + button_index), down, com_eventTime);
}

static void IN_Gamepad_ConfigureSensors(void)
{
    gp.has_gyro = false;
    gp.has_accel = false;
    gp.gyro_sensor_type = SDL_SENSOR_INVALID;
    gp.accel_sensor_type = SDL_SENSOR_INVALID;
    gp.last_gyro_sensor_ns = 0;
    gp.last_accel_sensor_ns = 0;
    IN_Gyro_Init(&gp.gyro);

    if (!gp.gamepad)
        return;

    static const SDL_SensorType gyro_candidates[] = { SDL_SENSOR_GYRO, SDL_SENSOR_GYRO_R, SDL_SENSOR_GYRO_L };
    for (size_t i = 0; i < q_countof(gyro_candidates); i++) {
        if (SDL_GamepadHasSensor(gp.gamepad, gyro_candidates[i])) {
            if (SDL_SetGamepadSensorEnabled(gp.gamepad, gyro_candidates[i], true)) {
                gp.has_gyro = true;
                gp.gyro_sensor_type = gyro_candidates[i];
                break;
            }
        }
    }

    static const SDL_SensorType accel_candidates[] = { SDL_SENSOR_ACCEL, SDL_SENSOR_ACCEL_R, SDL_SENSOR_ACCEL_L };
    for (size_t i = 0; i < q_countof(accel_candidates); i++) {
        if (SDL_GamepadHasSensor(gp.gamepad, accel_candidates[i])) {
            if (SDL_SetGamepadSensorEnabled(gp.gamepad, accel_candidates[i], true)) {
                gp.has_accel = true;
                gp.accel_sensor_type = accel_candidates[i];
                break;
            }
        }
    }

    if (gp.has_gyro) {
        float rate = SDL_GetGamepadSensorDataRate(gp.gamepad, gp.gyro_sensor_type);
        Com_Printf("Gamepad IMU enabled: gyro=%.0f Hz, accel=%s\n",
                   rate > 0.0f ? rate : 0.0f, gp.has_accel ? "yes" : "no");
    }
}

static void IN_Gamepad_HudNotice(const char *msg)
{
    if (!msg || !msg[0])
        return;
    if (Com_GameUsesQ1Runtime()) {
        Q1_CL_CenterPrint(msg);
    } else if (cgame && cgame->ParseCenterPrint) {
        cgame->ParseCenterPrint(msg, 0, false);
    }
}

static void IN_Gamepad_UpdateBatteryLabel(void)
{
    int pct = -1;
    SDL_PowerState st = SDL_POWERSTATE_UNKNOWN;
    if (gp.gamepad) {
        st = SDL_GetGamepadPowerInfo(gp.gamepad, &pct);
    } else if (gp.joystick) {
        st = SDL_GetJoystickPowerInfo(gp.joystick, &pct);
    } else {
        Q_strlcpy(gp.battery_label, "Disconnected", sizeof(gp.battery_label));
        IN_Pad_UpdateBatteryNotice(&gp.battery_notice, false, -1);
        return;
    }

    switch (st) {
    case SDL_POWERSTATE_NO_BATTERY:
        Q_strlcpy(gp.battery_label, "Wired", sizeof(gp.battery_label));
        break;
    case SDL_POWERSTATE_CHARGING:
        if (pct >= 0)
            Q_snprintf(gp.battery_label, sizeof(gp.battery_label), "Charging (%d%%)", pct);
        else
            Q_strlcpy(gp.battery_label, "Charging", sizeof(gp.battery_label));
        break;
    case SDL_POWERSTATE_CHARGED:
        Q_strlcpy(gp.battery_label, "100% (Full)", sizeof(gp.battery_label));
        break;
    case SDL_POWERSTATE_ON_BATTERY:
        if (pct >= 0)
            Q_snprintf(gp.battery_label, sizeof(gp.battery_label), "%d%%", pct);
        else
            Q_strlcpy(gp.battery_label, "Battery", sizeof(gp.battery_label));
        break;
    default:
        Q_strlcpy(gp.battery_label, "Unknown", sizeof(gp.battery_label));
        break;
    }

    if (IN_Pad_UpdateBatteryNotice(&gp.battery_notice, st == SDL_POWERSTATE_ON_BATTERY, pct)) {
        Com_WPrintf("Controller battery low (%d%%): %s\n", pct, gp.active_name[0] ? gp.active_name : "Gamepad");
        if (cls.state == ca_active && !(cls.key_dest & (KEY_MENU | KEY_CONSOLE))) {
            IN_Gamepad_HudNotice(va("Controller battery low (%d%%)", pct));
        }
    }
}

static void IN_Gamepad_UpdateLightbar(void)
{
    if (!gp.gamepad || !gp.has_led || !joy_led || !joy_led->integer)
        return;

    if (gp.last_led_update_ms && (com_eventTime - gp.last_led_update_ms) < 80u)
        return;
    gp.last_led_update_ms = com_eventTime;

    uint8_t r = 36, g = 96, b = 180; // Calm blue in menus / idle
    if (Com_GameUsesQ1Runtime() && Q1_CL_IsActive() && !(cls.key_dest & (KEY_MENU | KEY_CONSOLE))) {
        /* Quake 1 / Q1RE / Hexen II health, damage, underwater & powerup lightbar (#92) */
        int hp = q1_cl.stats[Q1_STAT_HEALTH];
        float dmg = (float)q1_cl.cshifts[Q1_CSHIFT_DAMAGE].percent / 255.0f;
        if (dmg > 0.18f) {
            r = 255; g = 24; b = 16; // Immediate red flash on damage
        } else if (hp <= 0) {
            r = 90; g = 0; b = 0;
        } else if (q1_cl.items & Q1_IT_QUAD) {
            r = 60; g = 110; b = 255; // Quad Damage royal blue
        } else if (q1_cl.items & Q1_IT_INVULNERABILITY) {
            r = 255; g = 40; b = 40; // Pentagram crimson
        } else if (q1_cl.items & Q1_IT_INVISIBILITY) {
            r = 160; g = 175; b = 210; // Ring of Shadows spectral mist
        } else if (hp < 25) {
            float pulse = 0.5f + 0.5f * sinf((float)com_eventTime * 0.012f);
            r = (uint8_t)(120 + (int)(135.0f * pulse));
            g = 12;
            b = 8;
        } else if (hp < 60) {
            r = 220; g = 135; b = 18; // Amber warning
        } else if (q1_cl.inwater) {
            r = 24; g = 160; b = 220; // Cyan underwater
        } else {
            r = 28; g = 185; b = 88; // Healthy emerald
        }
    } else if (cls.state == ca_active && !(cls.key_dest & (KEY_MENU | KEY_CONSOLE)) && !Com_GameUsesQ1Runtime()) {
        int hp = 100;
        bool has_hp = cl.frame.valid && IN_Gamepad_ReadProfileHealthArmor(&hp, NULL);
        float dmg = cl.refdef.damage_blend[3];
        if (dmg > 0.18f) {
            r = 255; g = 24; b = 16; // Immediate red flash on damage
        } else if (has_hp && hp <= 0) {
            r = 90; g = 0; b = 0;
        } else if (has_hp && hp < 25) {
            float pulse = 0.5f + 0.5f * sinf((float)com_eventTime * 0.012f);
            r = (uint8_t)(120 + (int)(135.0f * pulse));
            g = 12;
            b = 8;
        } else if (has_hp && hp < 60) {
            r = 220; g = 135; b = 18; // Amber warning
        } else if (cl.refdef.rdflags & RDF_UNDERWATER) {
            r = 24; g = 160; b = 220; // Cyan underwater
        } else {
            r = 28; g = 185; b = 88; // Healthy emerald
        }
    }

    if (!gp.led_valid || r != gp.last_led_rgb[0] || g != gp.last_led_rgb[1] || b != gp.last_led_rgb[2]) {
        SDL_SetGamepadLED(gp.gamepad, r, g, b);
        gp.last_led_rgb[0] = r;
        gp.last_led_rgb[1] = g;
        gp.last_led_rgb[2] = b;
        gp.led_valid = true;
    }
}

static void IN_Gamepad_StopHardwareRumble(void)
{
    if (!gp.rumble_hardware_active)
        return;
    if (gp.gamepad) {
        SDL_RumbleGamepad(gp.gamepad, 0, 0, 0);
        if (gp.has_trigger_rumble)
            SDL_RumbleGamepadTriggers(gp.gamepad, 0, 0, 0);
    } else if (gp.joystick) {
        SDL_RumbleJoystick(gp.joystick, 0, 0, 0);
    }
    gp.rumble_hardware_active = false;
}

static void IN_Gamepad_ResetAdaptiveTriggers(void)
{
    if (!gp.gamepad || !gp.is_dualsense || !gp.trigger_report_active)
        return;
    uint8_t off_report[IN_DUALSENSE_EFFECT_REPORT_SIZE];
    if (IN_DualSense_BuildTriggerReport(NULL, NULL, off_report)) {
        (void)SDL_SendGamepadEffect(gp.gamepad, off_report, (int)sizeof(off_report));
    }
    memset(gp.last_trigger_report, 0, sizeof(gp.last_trigger_report));
    gp.trigger_report_active = false;
}

static void IN_Gamepad_UpdateAdaptiveTriggers(void)
{
    if (!gp.gamepad || !gp.is_dualsense)
        return;

    bool enabled = (joy_adaptive_triggers && joy_adaptive_triggers->integer != 0);
    bool in_game = !(cls.key_dest & (KEY_MENU | KEY_CONSOLE)) &&
                   ((Com_GameUsesQ1Runtime() && Q1_CL_IsActive() && !q1_cls.demoplayback) ||
                    (!Com_GameUsesQ1Runtime() && cls.state == ca_active && !cls.demo.playback));

    if (!enabled || !in_game) {
        IN_Gamepad_ResetAdaptiveTriggers();
        return;
    }

    if (gp.last_trigger_update_ms && (com_eventTime - gp.last_trigger_update_ms) < 80u)
        return;
    gp.last_trigger_update_ms = com_eventTime;

    bool is_q1 = Com_GameUsesQ1Runtime();
    int active_weapon = is_q1 ? q1_cl.stats[Q1_STAT_ACTIVEWEAPON] : cl.frame.ps.gunindex;
    float strength = joy_adaptive_triggers_strength ? joy_adaptive_triggers_strength->value : 0.7f;

    in_trigger_effect_t left_fx, right_fx;
    IN_DualSense_ProfileForWeapon(is_q1, active_weapon, strength, &left_fx, &right_fx);

    uint8_t report[IN_DUALSENSE_EFFECT_REPORT_SIZE];
    if (!IN_DualSense_BuildTriggerReport(&left_fx, &right_fx, report))
        return;

    if (!gp.trigger_report_active ||
        memcmp(report, gp.last_trigger_report, sizeof(report)) != 0) {
        if (SDL_SendGamepadEffect(gp.gamepad, report, (int)sizeof(report))) {
            memcpy(gp.last_trigger_report, report, sizeof(report));
            gp.trigger_report_active = true;
        }
    }
}

static void IN_Gamepad_DetachActiveSensors(void)
{
    IN_Gamepad_StopHardwareRumble();
    IN_Gamepad_ResetAdaptiveTriggers();

    if (gp.gamepad) {
        if (gp.has_gyro && gp.gyro_sensor_type != SDL_SENSOR_INVALID)
            SDL_SetGamepadSensorEnabled(gp.gamepad, gp.gyro_sensor_type, false);
        if (gp.has_accel && gp.accel_sensor_type != SDL_SENSOR_INVALID)
            SDL_SetGamepadSensorEnabled(gp.gamepad, gp.accel_sensor_type, false);
    }
    gp.gamepad = NULL;
    gp.joystick = NULL;
    gp.active_id = 0;
    gp.active_index = 0;
    gp.active_name[0] = '\0';
    gp.prompt_family[0] = '\0';
    Q_strlcpy(gp.battery_label, "Disconnected", sizeof(gp.battery_label));
    gp.has_gyro = false;
    gp.has_accel = false;
    gp.has_trigger_rumble = false;
    gp.has_led = false;
    gp.led_valid = false;
    gp.is_dualsense = false;
    gp.trigger_report_active = false;
    gp.touchpad_touched = false;
    gp.gyro_sensor_type = SDL_SENSOR_INVALID;
    gp.accel_sensor_type = SDL_SENSOR_INVALID;
    gp.last_gyro_sensor_ns = 0;
    gp.last_accel_sensor_ns = 0;
}

static void IN_Gamepad_CloseAllSlots(void)
{
    IN_Gamepad_DetachActiveSensors();
    for (int i = 0; i < gp.slot_count; i++) {
        if (gp.slots[i].gamepad) {
            SDL_CloseGamepad(gp.slots[i].gamepad);
            gp.slots[i].gamepad = NULL;
        }
        if (gp.slots[i].joystick) {
            SDL_CloseJoystick(gp.slots[i].joystick);
            gp.slots[i].joystick = NULL;
        }
    }
    gp.slot_count = 0;
    memset(gp.slots, 0, sizeof(gp.slots));
}

static void IN_Gamepad_CloseActiveDevice(void)
{
    SDL_JoystickID old_id = gp.active_id;
    IN_Gamepad_DetachActiveSensors();
    for (int i = 0; i < gp.slot_count; i++) {
        if (gp.slots[i].id == old_id) {
            if (gp.slots[i].gamepad) SDL_CloseGamepad(gp.slots[i].gamepad);
            if (gp.slots[i].joystick) SDL_CloseJoystick(gp.slots[i].joystick);
            for (int j = i + 1; j < gp.slot_count; j++)
                gp.slots[j - 1] = gp.slots[j];
            gp.slot_count--;
            memset(&gp.slots[gp.slot_count], 0, sizeof(gp.slots[0]));
            break;
        }
    }
}

static void IN_Gamepad_MaybeAutoPauseOnDisconnect(bool was_active)
{
    bool enabled = !in_gamepadDisconnectPause || (in_gamepadDisconnectPause->integer != 0);
    bool is_q1 = Com_GameUsesQ1Runtime();
    bool in_game = is_q1 ? Q1_CL_IsActive() : (cls.state == ca_active);
    bool is_sp = is_q1 ? (q1_cl.maxclients <= 1) : (cl.maxclients <= 1);
    bool demo = is_q1 ? q1_cls.demoplayback : cls.demo.playback;
    bool paused = (sv_paused && sv_paused->integer != 0);
    bool in_ui = (cls.key_dest & (KEY_MENU | KEY_CONSOLE)) != 0;

    if (IN_Pad_ShouldAutoPauseOnDisconnect(enabled, in_game, is_sp, demo, paused, in_ui, was_active)) {
        Com_Printf("Active controller disconnected in single-player; auto-pausing.\n");
        IN_Gamepad_HudNotice("Controller disconnected - game paused");
        Cbuf_AddText(&cmd_buffer, "pause\n");
    }
}

static void IN_Gamepad_ActivateSlot(int slot_idx, bool is_handover)
{
    if (slot_idx < 0 || slot_idx >= gp.slot_count)
        return;

    gp_open_slot_t *s = &gp.slots[slot_idx];
    if (gp.active_id == s->id && (gp.gamepad == s->gamepad && gp.joystick == s->joystick)) {
        gp.active_index = s->list_index;
        return;
    }

    if (gp.gamepad || gp.joystick) {
        IN_Gamepad_DetachActiveSensors();
        IN_Gamepad_ResetState();
    }

    gp.gamepad = s->gamepad;
    gp.joystick = s->joystick;
    gp.active_id = s->id;
    gp.active_index = s->list_index;
    Q_strlcpy(gp.active_name, s->name[0] ? s->name : "SDL Gamepad", sizeof(gp.active_name));
    IN_Pad_HandoverReset(&gp.handover, (uint32_t)s->id, s->is_virtual_twin);

    if (gp.gamepad) {
        SDL_GamepadType real_type = SDL_GetRealGamepadType(gp.gamepad);
        if (real_type == SDL_GAMEPAD_TYPE_UNKNOWN)
            real_type = SDL_GetGamepadType(gp.gamepad);
        Q_strlcpy(gp.prompt_family,
                  IN_MapGamepadNameToPromptFamily(gp.active_name, (int)real_type),
                  sizeof(gp.prompt_family));

        SDL_PropertiesID props = SDL_GetGamepadProperties(gp.gamepad);
        gp.has_trigger_rumble = props ? SDL_GetBooleanProperty(props, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, false) : false;
        gp.has_led = props ? (SDL_GetBooleanProperty(props, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, false) ||
                              SDL_GetBooleanProperty(props, SDL_PROP_GAMEPAD_CAP_MONO_LED_BOOLEAN, false)) : false;
        gp.is_dualsense = (real_type == SDL_GAMEPAD_TYPE_PS5);

        IN_Gamepad_ConfigureSensors();
        gp.gyro_default_dt = 0.004f;
        if (gp.has_gyro && gp.gyro_sensor_type != SDL_SENSOR_INVALID) {
            float rate = SDL_GetGamepadSensorDataRate(gp.gamepad, gp.gyro_sensor_type);
            if (rate >= 10.0f && rate <= 2000.0f)
                gp.gyro_default_dt = 1.0f / rate;
        }
        IN_Gamepad_UpdateBatteryLabel();

        Com_Printf("Gamepad %s: %s (id=%u, family=%s, gyro=%d, triggers=%d, led=%d)\n",
                   is_handover ? "handover" : "opened",
                   gp.active_name, (unsigned)s->id, gp.prompt_family,
                   gp.has_gyro ? 1 : 0, gp.has_trigger_rumble ? 1 : 0, gp.has_led ? 1 : 0);
        if (joy_default_binds && joy_default_binds->integer) {
            IN_Gamepad_ApplyDefaultBinds(false);
        }
    } else if (gp.joystick) {
        Q_strlcpy(gp.prompt_family,
                  IN_MapGamepadNameToPromptFamily(gp.active_name, 0),
                  sizeof(gp.prompt_family));
        IN_Gamepad_UpdateBatteryLabel();
        Com_Printf("Joystick %s: %s (id=%u, raw mapping)\n",
                   is_handover ? "handover" : "opened",
                   gp.active_name, (unsigned)s->id);
    }
}

static int IN_Gamepad_FindSlotById(SDL_JoystickID id)
{
    for (int i = 0; i < gp.slot_count; i++) {
        if (gp.slots[i].id == id)
            return i;
    }
    return -1;
}

static void IN_Gamepad_ConsiderHandoverFromSlot(int slot_idx, bool has_button, float max_trig, float max_stick)
{
    if (slot_idx < 0 || slot_idx >= gp.slot_count)
        return;

    const gp_open_slot_t *s = &gp.slots[slot_idx];
    in_pad_handover_candidate_t cand = {
        .instance_id = (uint32_t)s->id,
        .name = s->name,
        .is_virtual_twin = s->is_virtual_twin,
        .has_button_press = has_button,
        .max_trigger = max_trig,
        .max_stick = max_stick,
        .timestamp_ms = (uint64_t)com_eventTime,
    };

    bool auto_en = !in_gamepadAutoHandover || (in_gamepadAutoHandover->integer != 0);
    bool twin_ignored = false;
    if (IN_Pad_EvaluateHandover(&gp.handover, &cand, auto_en, &twin_ignored)) {
        IN_Gamepad_ActivateSlot(slot_idx, true);
    }
}

static void IN_Gamepad_ClearTrackedState(void)
{
    memset(gp.button_state, 0, sizeof(gp.button_state));
    memset(gp.joy_button_state, 0, sizeof(gp.joy_button_state));
    memset(gp.trigger_state, 0, sizeof(gp.trigger_state));
    memset(gp.left_dir_state, 0, sizeof(gp.left_dir_state));
    memset(gp.right_dir_state, 0, sizeof(gp.right_dir_state));
    memset(gp.menu_repeat_next_ms, 0, sizeof(gp.menu_repeat_next_ms));
    memset(gp.dpad_repeat_next_ms, 0, sizeof(gp.dpad_repeat_next_ms));
    gp.gyro_hold_down = false;
    gp.gyro_ratchet_down = false;
    gp.touchpad_touched = false;
    gp.pending_gyro_yaw_deg = 0.0f;
    gp.pending_gyro_pitch_deg = 0.0f;
    gp.direct_yaw_accum = 0.0f;
    gp.direct_pitch_accum = 0.0f;
    memset(gp.csqc_consumed, 0, sizeof(gp.csqc_consumed));
    gp.raw_lx = gp.raw_ly = gp.raw_rx = gp.raw_ry = 0.0f;
    gp.raw_lt = gp.raw_rt = 0.0f;
    gp.buttons_mask = 0;
    gp.classic_stats_valid = false;
    IN_AdaptiveStick_Reset(&gp.look_stick_state);
    IN_FlickStick_Reset(&gp.flick_state);
    IN_SmoothTurn_Reset(&gp.smooth_yaw);
    IN_SmoothTurn_Reset(&gp.smooth_pitch);
    IN_Haptic_Reset(&gp.haptics);
    IN_Gamepad_StopHardwareRumble();
    IN_Gamepad_ResetAdaptiveTriggers();
    memset(&gp.sample, 0, sizeof(gp.sample));
}

void IN_Gamepad_ResetState(void)
{
    IN_Gamepad_ClearTrackedState();
    Key_ClearGamepadStates();
}

static void IN_Gamepad_RefreshDevices(void)
{
    gp.topology_dirty = false;
    gp.topology_generation++;

    if (!gp.sdl_subsystem_active) {
        gp.connected_count = 0;
        if (in_availableGamepads)
            Cvar_SetByVar(in_availableGamepads, "", FROM_CODE);
        return;
    }

    int count = 0;
    SDL_JoystickID *ids = SDL_GetJoysticks(&count);
    gp.connected_count = (ids && count > 0) ? count : 0;

    char list[MAX_STRING_CHARS];
    list[0] = '\0';

    for (int i = 0; i < gp.connected_count; i++) {
        SDL_JoystickID id = ids[i];
        const char *name = SDL_IsGamepad(id)
            ? SDL_GetGamepadNameForID(id)
            : SDL_GetJoystickNameForID(id);
        if (!name || !name[0])
            name = "Unknown Controller";

        if (i > 0)
            Q_strlcat(list, ", ", sizeof(list));
        Q_strlcat(list, name, sizeof(list));
    }

    if (in_availableGamepads)
        Cvar_SetByVar(in_availableGamepads, list, FROM_CODE);

    /* Close slots whose SDL_JoystickID is no longer present */
    for (int s = 0; s < gp.slot_count; ) {
        bool still_here = false;
        for (int i = 0; i < gp.connected_count; i++) {
            if (ids[i] == gp.slots[s].id) {
                gp.slots[s].list_index = i;
                still_here = true;
                break;
            }
        }
        if (!still_here) {
            bool was_active = (gp.slots[s].id == gp.active_id);
            if (was_active) {
                IN_Gamepad_DetachActiveSensors();
                IN_Gamepad_ResetState();
            }
            if (gp.slots[s].gamepad) SDL_CloseGamepad(gp.slots[s].gamepad);
            if (gp.slots[s].joystick) SDL_CloseJoystick(gp.slots[s].joystick);
            for (int j = s + 1; j < gp.slot_count; j++)
                gp.slots[j - 1] = gp.slots[j];
            gp.slot_count--;
            memset(&gp.slots[gp.slot_count], 0, sizeof(gp.slots[0]));
            if (was_active) {
                Com_Printf("Gamepad disconnected.\n");
                IN_Gamepad_MaybeAutoPauseOnDisconnect(true);
            }
        } else {
            s++;
        }
    }

    if (gp.connected_count == 0) {
        SDL_free(ids);
        return;
    }

    /* Open all connected devices up to IN_MAX_OPEN_GAMEPADS so last-used
     * multi-pad auto-handover works seamlessly without closing/reopening. */
    for (int i = 0; i < gp.connected_count && gp.slot_count < IN_MAX_OPEN_GAMEPADS; i++) {
        SDL_JoystickID id = ids[i];
        if (IN_Gamepad_FindSlotById(id) >= 0)
            continue;

        gp_open_slot_t slot;
        memset(&slot, 0, sizeof(slot));
        slot.id = id;
        slot.list_index = i;
        if (SDL_IsGamepad(id)) {
            slot.gamepad = SDL_OpenGamepad(id);
            if (slot.gamepad) {
                const char *nm = SDL_GetGamepadName(slot.gamepad);
                Q_strlcpy(slot.name, (nm && nm[0]) ? nm : "SDL Gamepad", sizeof(slot.name));
            }
        }
        if (!slot.gamepad) {
            slot.joystick = SDL_OpenJoystick(id);
            if (slot.joystick) {
                const char *nm = SDL_GetJoystickName(slot.joystick);
                Q_strlcpy(slot.name, (nm && nm[0]) ? nm : "SDL Joystick", sizeof(slot.name));
            }
        }
        if (slot.gamepad || slot.joystick) {
            slot.is_virtual_twin = IN_Pad_IsVirtualRemapperName(slot.name);
            gp.slots[gp.slot_count++] = slot;
        }
    }

    int active_slot = (gp.active_id != 0) ? IN_Gamepad_FindSlotById(gp.active_id) : -1;
    int preferred = in_gamepadIndex ? in_gamepadIndex->integer : 0;
    if (preferred < 0 || preferred >= gp.connected_count)
        preferred = 0;

    bool auto_en = !in_gamepadAutoHandover || (in_gamepadAutoHandover->integer != 0);
    if (active_slot < 0 || (!auto_en && gp.slots[active_slot].list_index != preferred)) {
        int pref_slot = IN_Gamepad_FindSlotById(ids[preferred]);
        if (pref_slot < 0 && gp.slot_count > 0)
            pref_slot = 0;
        if (pref_slot >= 0)
            IN_Gamepad_ActivateSlot(pref_slot, false);
    } else {
        gp.active_index = gp.slots[active_slot].list_index;
    }

    SDL_free(ids);
}

static void IN_Gamepad_StartSubsystem(void)
{
    gp.deferred_start = false;

    if (Com_IsHeadless())
        return;

    if (gp.sdl_subsystem_active)
        return;

    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");

    if (!SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD)) {
        Com_WPrintf("SDL gamepad init failed: %s\n", SDL_GetError());
        return;
    }

    gp.sdl_subsystem_active = true;
    gp.topology_dirty = true;
    IN_Gamepad_RefreshDevices();
}

static void IN_Gamepad_StopSubsystem(void)
{
    gp.deferred_start = false;
    IN_Gamepad_CloseAllSlots();
    IN_Gamepad_ResetState();

    if (gp.sdl_subsystem_active) {
        SDL_QuitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD);
        gp.sdl_subsystem_active = false;
    }

    gp.connected_count = 0;
    gp.topology_dirty = false;
    gp.topology_generation++;
    if (in_availableGamepads)
        Cvar_SetByVar(in_availableGamepads, "", FROM_CODE);
}

static void in_gamepad_changed(cvar_t *self)
{
    if (self->integer) {
        IN_Gamepad_StartSubsystem();
    } else {
        IN_Gamepad_StopSubsystem();
    }
}

static void in_gamepad_index_changed(cvar_t *self)
{
    if (!gp.sdl_subsystem_active)
        return;
    int idx = self ? self->integer : 0;
    for (int i = 0; i < gp.slot_count; i++) {
        if (gp.slots[i].list_index == idx) {
            IN_Gamepad_ActivateSlot(i, false);
            return;
        }
    }
    gp.topology_dirty = true;
}

static void IN_Gamepad_HandleSensorEvent(const SDL_GamepadSensorEvent *ev)
{
    if (!ev || !gp.gamepad || ev->which != gp.active_id)
        return;

    if (gp.has_accel && ev->sensor == (Sint32)gp.accel_sensor_type) {
        if (gp.last_accel_sensor_ns != 0 && ev->sensor_timestamp != 0 &&
            ev->sensor_timestamp <= gp.last_accel_sensor_ns) {
            return;
        }
        float dt = 0.008f;
        if (gp.last_accel_sensor_ns != 0 && ev->sensor_timestamp > gp.last_accel_sensor_ns) {
            Uint64 diff_ns = ev->sensor_timestamp - gp.last_accel_sensor_ns;
            if (diff_ns < 200000000ull)
                dt = (float)diff_ns * 1e-9f;
        }
        gp.last_accel_sensor_ns = ev->sensor_timestamp;
        IN_Gyro_UpdateAccel(&gp.gyro, ev->data, dt);
        return;
    }

    if (gp.has_gyro && ev->sensor == (Sint32)gp.gyro_sensor_type) {
        if (gp.last_gyro_sensor_ns != 0 && ev->sensor_timestamp != 0 &&
            ev->sensor_timestamp <= gp.last_gyro_sensor_ns) {
            return;
        }
        float dt = (gp.gyro_default_dt > 0.0f) ? gp.gyro_default_dt : 0.004f;
        if (gp.last_gyro_sensor_ns != 0 && ev->sensor_timestamp > gp.last_gyro_sensor_ns) {
            Uint64 diff_ns = ev->sensor_timestamp - gp.last_gyro_sensor_ns;
            if (diff_ns < 200000000ull)
                dt = (float)diff_ns * 1e-9f;
        }
        gp.last_gyro_sensor_ns = ev->sensor_timestamp;

        in_gyro_params_t params = IN_Gamepad_BuildGyroParams();
        bool active = (cls.active == ACT_ACTIVATED) && IN_Gamepad_IsGyroAimingActive();
        in_gyro_output_t out = IN_Gyro_UpdateSample(&gp.gyro, ev->data, dt, active, &params);
        if (active) {
            gp.pending_gyro_yaw_deg += out.yaw_right_deg;
            gp.pending_gyro_pitch_deg += out.pitch_down_deg;
        }
    }
}

bool IN_Gamepad_HandleSDLEvent(const void *sdl_event)
{
    const SDL_Event *event = (const SDL_Event *)sdl_event;
    if (!event)
        return false;

    switch (event->type) {
    case SDL_EVENT_JOYSTICK_ADDED:
    case SDL_EVENT_GAMEPAD_ADDED:
    case SDL_EVENT_GAMEPAD_REMAPPED:
        if (gp.sdl_subsystem_active)
            gp.topology_dirty = true;
        return true;

    case SDL_EVENT_JOYSTICK_REMOVED:
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (gp.sdl_subsystem_active) {
            SDL_JoystickID removed_id = (event->type == SDL_EVENT_GAMEPAD_REMOVED)
                ? event->gdevice.which
                : event->jdevice.which;
            if (removed_id == gp.active_id) {
                IN_Gamepad_CloseActiveDevice();
                IN_Gamepad_ResetState();
                IN_Gamepad_MaybeAutoPauseOnDisconnect(true);
            }
            gp.topology_dirty = true;
        }
        return true;

    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
        if (gp.sdl_subsystem_active)
            IN_Gamepad_HandleSensorEvent(&event->gsensor);
        return true;

    case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
        if (gp.gamepad && event->gtouchpad.which == gp.active_id)
            gp.touchpad_touched = true;
        return true;

    case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
        if (gp.gamepad && event->gtouchpad.which == gp.active_id) {
            // Check whether any finger remains on the touchpad
            bool still_down = false;
            int n_pads = SDL_GetNumGamepadTouchpads(gp.gamepad);
            for (int p = 0; p < n_pads && !still_down; p++) {
                int n_fingers = SDL_GetNumGamepadTouchpadFingers(gp.gamepad, p);
                for (int f = 0; f < n_fingers; f++) {
                    bool down = false;
                    if (SDL_GetGamepadTouchpadFinger(gp.gamepad, p, f, &down, NULL, NULL, NULL) && down) {
                        still_down = true;
                        break;
                    }
                }
            }
            gp.touchpad_touched = still_down;
        }
        return true;

    case SDL_EVENT_JOYSTICK_BATTERY_UPDATED:
        if (gp.sdl_subsystem_active)
            IN_Gamepad_UpdateBatteryLabel();
        return true;

    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
        int sidx = IN_Gamepad_FindSlotById(event->gbutton.which);
        if (sidx >= 0)
            IN_Gamepad_ConsiderHandoverFromSlot(sidx, true, 0.0f, 0.0f);
        return true;
    }

    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        int sidx = IN_Gamepad_FindSlotById(event->gaxis.which);
        if (sidx >= 0) {
            float v = fabsf(IN_NormalizeSignedAxis16(event->gaxis.value));
            bool is_trig = (event->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ||
                            event->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
            IN_Gamepad_ConsiderHandoverFromSlot(sidx, false, is_trig ? v : 0.0f, is_trig ? 0.0f : v);
        }
        return true;
    }

    case SDL_EVENT_JOYSTICK_BUTTON_DOWN: {
        int sidx = IN_Gamepad_FindSlotById(event->jbutton.which);
        if (sidx >= 0 && !gp.slots[sidx].gamepad)
            IN_Gamepad_ConsiderHandoverFromSlot(sidx, true, 0.0f, 0.0f);
        return true;
    }

    case SDL_EVENT_JOYSTICK_AXIS_MOTION: {
        int sidx = IN_Gamepad_FindSlotById(event->jaxis.which);
        if (sidx >= 0 && !gp.slots[sidx].gamepad) {
            float v = fabsf(IN_NormalizeSignedAxis16(event->jaxis.value));
            IN_Gamepad_ConsiderHandoverFromSlot(sidx, false, 0.0f, v);
        }
        return true;
    }

    case SDL_EVENT_JOYSTICK_BALL_MOTION:
    case SDL_EVENT_JOYSTICK_HAT_MOTION:
    case SDL_EVENT_JOYSTICK_BUTTON_UP:
    case SDL_EVENT_JOYSTICK_UPDATE_COMPLETE:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_GAMEPAD_UPDATE_COMPLETE:
    case SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED:
        return true;

    default:
        return false;
    }
}

static void IN_Gamepad_UpdateStickDigital(
    float x, float y,
    bool dir_state[PAD_DIR_COUNT],
    const int dir_keys[PAD_DIR_COUNT],
    bool allow_menu_repeat)
{
    const float press_thresh = 0.55f;
    const float release_thresh = 0.35f;
    const float values[PAD_DIR_COUNT] = { -y, y, -x, x };
    bool in_menu = allow_menu_repeat && ((Key_GetDest() & (KEY_MENU | KEY_CONSOLE)) != 0);

    for (int i = 0; i < PAD_DIR_COUNT; i++) {
        bool was_down = dir_state[i];
        bool now_down = was_down ? (values[i] > release_thresh) : (values[i] >= press_thresh);

        if (now_down != was_down) {
            dir_state[i] = now_down;
            IN_Gamepad_EmitPadKey(dir_keys[i], now_down);
            if (now_down && in_menu) {
                gp.menu_repeat_next_ms[i] = com_eventTime + 350u;
            } else {
                gp.menu_repeat_next_ms[i] = 0;
            }
        } else if (now_down && in_menu && gp.menu_repeat_next_ms[i] &&
                   (int)(com_eventTime - gp.menu_repeat_next_ms[i]) >= 0) {
            Key_Event((unsigned)dir_keys[i], true, com_eventTime);
            gp.menu_repeat_next_ms[i] = com_eventTime + 120u;
        }
    }
}

static void IN_Gamepad_StepHapticsHardware(float dt_sec)
{
    in_haptic_params_t hp = IN_Gamepad_BuildHapticParams();
    bool gyro_active = IN_Gamepad_IsGyroAimingActive();
    in_haptic_output_t out = IN_Haptic_Step(&gp.haptics, dt_sec, gyro_active, gp.gyro.last_active_dps, &hp);

    if (!gp.gamepad && !gp.joystick)
        return;

    if (!out.active) {
        IN_Gamepad_StopHardwareRumble();
        return;
    }

    // Throttle hardware rumble reports to <= ~60 Hz so USB/Bluetooth HID queues stay responsive
    if (gp.rumble_hardware_active && gp.last_rumble_sent_ms &&
        (com_eventTime - gp.last_rumble_sent_ms) < 16u) {
        return;
    }
    gp.last_rumble_sent_ms = com_eventTime;
    gp.rumble_hardware_active = true;

    Uint16 low_u16 = (Uint16)(out.low_motor * 65535.0f + 0.5f);
    Uint16 high_u16 = (Uint16)(out.high_motor * 65535.0f + 0.5f);

    if (gp.gamepad) {
        SDL_RumbleGamepad(gp.gamepad, low_u16, high_u16, 120u);
        if (gp.has_trigger_rumble) {
            Uint16 lt_u16 = (Uint16)(out.left_trigger * 65535.0f + 0.5f);
            Uint16 rt_u16 = (Uint16)(out.right_trigger * 65535.0f + 0.5f);
            SDL_RumbleGamepadTriggers(gp.gamepad, lt_u16, rt_u16, 120u);
        }
    } else if (gp.joystick) {
        SDL_RumbleJoystick(gp.joystick, low_u16, high_u16, 120u);
    }
}

static void IN_Gamepad_PollActiveDevice(float dt_sec)
{
    memset(&gp.sample, 0, sizeof(gp.sample));

    float trig_thresh = joy_trigger_threshold ? Q_clipf(joy_trigger_threshold->value, 0.05f, 0.95f) : 0.25f;

    static const int left_dir_keys[PAD_DIR_COUNT] = {
        K_PAD0_LEFTSTICK_UP, K_PAD0_LEFTSTICK_DOWN,
        K_PAD0_LEFTSTICK_LEFT, K_PAD0_LEFTSTICK_RIGHT
    };
    static const int right_dir_keys[PAD_DIR_COUNT] = {
        K_PAD0_RIGHTSTICK_UP, K_PAD0_RIGHTSTICK_DOWN,
        K_PAD0_RIGHTSTICK_LEFT, K_PAD0_RIGHTSTICK_RIGHT
    };

    float raw_lx = 0.0f, raw_ly = 0.0f;
    float raw_rx = 0.0f, raw_ry = 0.0f;
    float raw_lt = 0.0f, raw_rt = 0.0f;
    uint32_t buttons_mask = 0;
    bool has_device = (gp.gamepad != NULL || gp.joystick != NULL);

    if (gp.gamepad) {
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++) {
            bool down = SDL_GetGamepadButton(gp.gamepad, (SDL_GamepadButton)b);
            if (down && b < 21)
                buttons_mask |= (1u << (unsigned)b);
            int key = IN_Gamepad_MapSDLButton((SDL_GamepadButton)b);
            if (key >= 0) {
                IN_Gamepad_EmitPadKey(key, down);
            }
        }

        /* Hold-repeat D-pad in menus and retained console/OSK for smooth grid traversal */
        {
            static const int dpad_keys[PAD_DIR_COUNT] = {
                K_PAD0_DPAD_UP, K_PAD0_DPAD_DOWN, K_PAD0_DPAD_LEFT, K_PAD0_DPAD_RIGHT
            };
            bool repeat_ctx = (Key_GetDest() & (KEY_MENU | KEY_CONSOLE)) != 0;
            for (int i = 0; i < PAD_DIR_COUNT; i++) {
                bool down = gp.button_state[dpad_keys[i] - K_PAD0_FIRST];
                if (down && repeat_ctx) {
                    if (gp.dpad_repeat_next_ms[i] == 0) {
                        gp.dpad_repeat_next_ms[i] = com_eventTime + 350u;
                    } else if ((int)(com_eventTime - gp.dpad_repeat_next_ms[i]) >= 0) {
                        Key_Event((unsigned)dpad_keys[i], true, com_eventTime);
                        gp.dpad_repeat_next_ms[i] = com_eventTime + 110u;
                    }
                } else {
                    gp.dpad_repeat_next_ms[i] = 0;
                }
            }
        }

        // Triggers with press/release hysteresis
        float lt = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
        float rt = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
        if (lt < 0.0f) lt = 0.0f;
        if (rt < 0.0f) rt = 0.0f;
        raw_lt = lt;
        raw_rt = rt;

        bool lt_down = gp.trigger_state[0] ? (lt > trig_thresh * 0.7f) : (lt >= trig_thresh);
        bool rt_down = gp.trigger_state[1] ? (rt > trig_thresh * 0.7f) : (rt >= trig_thresh);
        if (lt_down) buttons_mask |= (1u << 21);
        if (rt_down) buttons_mask |= (1u << 22);
        gp.trigger_state[0] = lt_down;
        gp.trigger_state[1] = rt_down;
        IN_Gamepad_EmitPadKey(K_PAD0_LEFTTRIGGER, lt_down);
        IN_Gamepad_EmitPadKey(K_PAD0_RIGHTTRIGGER, rt_down);

        raw_lx = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_LEFTX));
        raw_ly = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_LEFTY));
        raw_rx = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_RIGHTX));
        raw_ry = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_RIGHTY));

        // Forward SDL3 analog gamepad axes to Q1 CSQC_InputEvent(IE_JOYAXIS)
        if (Com_GameIsQ1() && cls.key_dest == KEY_GAME && Q1_CSQC_IsActive()) {
            static float last_csqc_axes[6] = { 0 };
            float cur_axes[6] = { raw_lx, raw_ly, raw_rx, raw_ry, lt, rt };
            for (int ax = 0; ax < 6; ax++) {
                if (fabsf(cur_axes[ax] - last_csqc_axes[ax]) > 0.001f) {
                    last_csqc_axes[ax] = cur_axes[ax];
                    gp.csqc_consumed[ax] = Q1_CSQC_InputEvent(Q1_IE_JOYAXIS, (float)ax, cur_axes[ax], 0);
                }
                if (gp.csqc_consumed[ax]) {
                    if (ax == 0) raw_lx = 0.0f;
                    else if (ax == 1) raw_ly = 0.0f;
                    else if (ax == 2) raw_rx = 0.0f;
                    else if (ax == 3) raw_ry = 0.0f;
                }
            }
        } else {
            memset(gp.csqc_consumed, 0, sizeof(gp.csqc_consumed));
        }

        // Poll sensors as fallback if no SDL_EVENT_GAMEPAD_SENSOR_UPDATE arrived yet
        if (gp.has_accel && gp.last_accel_sensor_ns == 0) {
            float accel[3] = { 0.0f, 0.0f, 0.0f };
            if (SDL_GetGamepadSensorData(gp.gamepad, gp.accel_sensor_type, accel, 3)) {
                IN_Gyro_UpdateAccel(&gp.gyro, accel, dt_sec);
            }
        }
        if (gp.has_gyro && gp.last_gyro_sensor_ns == 0) {
            float gyro[3] = { 0.0f, 0.0f, 0.0f };
            if (SDL_GetGamepadSensorData(gp.gamepad, gp.gyro_sensor_type, gyro, 3)) {
                in_gyro_params_t gparams = IN_Gamepad_BuildGyroParams();
                bool active = IN_Gamepad_IsGyroAimingActive();
                in_gyro_output_t gout = IN_Gyro_UpdateSample(&gp.gyro, gyro, dt_sec, active, &gparams);
                if (active) {
                    gp.pending_gyro_yaw_deg += gout.yaw_right_deg;
                    gp.pending_gyro_pitch_deg += gout.pitch_down_deg;
                }
            }
        }
    } else if (gp.joystick) {
        int num_buttons = SDL_GetNumJoystickButtons(gp.joystick);
        if (num_buttons > 32)
            num_buttons = 32;
        for (int b = 0; b < num_buttons; b++) {
            bool down = SDL_GetJoystickButton(gp.joystick, b);
            IN_Gamepad_EmitRawJoyKey(b, down);
        }

        if (SDL_GetNumJoystickHats(gp.joystick) > 0) {
            Uint8 hat = SDL_GetJoystickHat(gp.joystick, 0);
            IN_Gamepad_EmitPadKey(K_PAD0_DPAD_UP, (hat & SDL_HAT_UP) != 0);
            IN_Gamepad_EmitPadKey(K_PAD0_DPAD_DOWN, (hat & SDL_HAT_DOWN) != 0);
            IN_Gamepad_EmitPadKey(K_PAD0_DPAD_LEFT, (hat & SDL_HAT_LEFT) != 0);
            IN_Gamepad_EmitPadKey(K_PAD0_DPAD_RIGHT, (hat & SDL_HAT_RIGHT) != 0);
        }

        int num_axes = SDL_GetNumJoystickAxes(gp.joystick);
        if (num_axes >= 2) {
            raw_lx = IN_NormalizeSignedAxis16(SDL_GetJoystickAxis(gp.joystick, 0));
            raw_ly = IN_NormalizeSignedAxis16(SDL_GetJoystickAxis(gp.joystick, 1));
        }
        if (num_axes >= 4) {
            raw_rx = IN_NormalizeSignedAxis16(SDL_GetJoystickAxis(gp.joystick, 2));
            raw_ry = IN_NormalizeSignedAxis16(SDL_GetJoystickAxis(gp.joystick, 3));
        }
    }

    if (gp.synth_stick_active) {
        raw_lx = gp.synth_lx;
        raw_ly = gp.synth_ly;
        raw_rx = gp.synth_rx;
        raw_ry = gp.synth_ry;
    }
    if (gp.synth_panel_active) {
        raw_lt = gp.synth_lt;
        raw_rt = gp.synth_rt;
        buttons_mask = gp.synth_buttons_mask;
    }

    gp.raw_lt = raw_lt;
    gp.raw_rt = raw_rt;
    gp.buttons_mask = buttons_mask;

    if (!gp.synth_panel_active && (!gp.last_trace_ms || (com_eventTime - gp.last_trace_ms) >= 33u)) {
        gp.last_trace_ms = com_eventTime;
        float speed = hypotf(gp.gyro.last_yaw_dps, gp.gyro.last_pitch_dps);
        gp.gyro_trace[gp.gyro_trace_pos & 15u] = speed;
        gp.gyro_trace_pos++;
    }

    if (has_device) {
        IN_Gamepad_UpdateStickDigital(raw_lx, raw_ly, gp.left_dir_state, left_dir_keys, true);
        IN_Gamepad_UpdateStickDigital(raw_rx, raw_ry, gp.right_dir_state, right_dir_keys, false);
    }

    IN_Gamepad_BuildSampleFromAxes(raw_lx, raw_ly, raw_rx, raw_ry, dt_sec, has_device);
}

void IN_Gamepad_Init(void)
{
    IN_Gyro_Init(&gp.gyro);
    IN_Haptic_Reset(&gp.haptics);
    Q_strlcpy(gp.battery_label, "Disconnected", sizeof(gp.battery_label));

    IN_Gamepad_RegisterCvarsAndCmds();
    in_gamepad->changed = in_gamepad_changed;
    in_gamepadIndex->changed = in_gamepad_index_changed;

    if (in_gamepad->integer) {
        /* Defer SDL joystick/gamepad HID & XInput enumeration out of CL_Init
         * until the first live IN_Gamepad_Frame() tick so startup and initial
         * map loads do not block on OS device probing. */
        if (!Com_IsHeadless()) {
            gp.deferred_start = true;
        }
    } else {
        IN_Gamepad_StopSubsystem();
    }
}

void IN_Gamepad_Shutdown(void)
{
    if (in_gamepad)
        in_gamepad->changed = NULL;
    if (in_gamepadIndex)
        in_gamepadIndex->changed = NULL;

    IN_Gamepad_StopSubsystem();
}

void IN_Gamepad_Frame(void)
{
    uint64_t now_us = Sys_Microseconds();
    float dt_sec = 0.016f;
    bool throttle_poll = false;
    if (gp.last_frame_us != 0 && now_us >= gp.last_frame_us) {
        uint64_t elapsed_us = now_us - gp.last_frame_us;
        if (elapsed_us < 1000ULL) {
            throttle_poll = true;
        } else {
            if (elapsed_us > 100000ULL)
                elapsed_us = 100000ULL;
            dt_sec = (float)elapsed_us * 1e-6f;
        }
    }

    if (Com_IsHeadless()) {
        // Never touch SDL joystick/gamepad hardware in headless sessions.
        // Only step pure software/synthetic state when +set in_synthetic 1 is active.
        if (!gp.in_synthetic_cvar)
            gp.in_synthetic_cvar = Cvar_FindVar("in_synthetic");
        if (!gp.in_synthetic_cvar || !gp.in_synthetic_cvar->integer)
            return;

        gp.last_frame_us = now_us;
        gp.last_frame_ms = com_eventTime;
        float lx = gp.synth_stick_active ? gp.synth_lx : 0.0f;
        float ly = gp.synth_stick_active ? gp.synth_ly : 0.0f;
        float rx = gp.synth_stick_active ? gp.synth_rx : 0.0f;
        float ry = gp.synth_stick_active ? gp.synth_ry : 0.0f;
        IN_Gamepad_BuildSampleFromAxes(lx, ly, rx, ry, dt_sec, false);
        in_haptic_params_t hp = IN_Gamepad_BuildHapticParams();
        IN_Haptic_Step(&gp.haptics, dt_sec, IN_Gamepad_IsGyroAimingActive(), gp.gyro.last_active_dps, &hp);
        return;
    }

    if (gp.deferred_start && in_gamepad && in_gamepad->integer) {
        IN_Gamepad_StartSubsystem();
    }

    if (gp.sdl_subsystem_active) {
        // When SDL video is NOT active (e.g. win32wgl, x11, wayland), pump SDL
        // event maintenance here and drain ALL pending joystick/gamepad events cleanly
        // without touching any native OS window queue.
        if (!SDL_WasInit(SDL_INIT_VIDEO)) {
            SDL_PumpEvents();
            SDL_Event events[64];
            for (int iter = 0; iter < 16; iter++) {
                int n = SDL_PeepEvents(events, q_countof(events), SDL_GETEVENT,
                                       SDL_EVENT_JOYSTICK_AXIS_MOTION,
                                       SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED);
                if (n <= 0)
                    break;
                for (int i = 0; i < n; i++) {
                    IN_Gamepad_HandleSDLEvent(&events[i]);
                }
                if (n < (int)q_countof(events))
                    break;
            }
        }

        if (gp.topology_dirty) {
            IN_Gamepad_RefreshDevices();
        }
    }

    if (cls.active != ACT_ACTIVATED) {
        if (gp.sample.active || gp.rumble_hardware_active) {
            IN_Gamepad_ResetState();
        }
        gp.last_frame_us = now_us;
        gp.last_frame_ms = com_eventTime;
        return;
    }

    if (throttle_poll) {
        /* Still expose any newly arrived gyro deltas without re-running aim-assist/haptics */
        if (fabsf(gp.pending_gyro_yaw_deg) > 1e-6f || fabsf(gp.pending_gyro_pitch_deg) > 1e-6f) {
            gp.direct_yaw_accum += gp.pending_gyro_yaw_deg;
            gp.direct_pitch_accum += gp.pending_gyro_pitch_deg;
            gp.pending_gyro_yaw_deg = 0.0f;
            gp.pending_gyro_pitch_deg = 0.0f;
            gp.sample.direct_yaw_deg = gp.direct_yaw_accum;
            gp.sample.direct_pitch_deg = gp.direct_pitch_accum;
            gp.sample.active = true;
        }
        return;
    }

    gp.last_frame_us = now_us;
    gp.last_frame_ms = com_eventTime;

    IN_Gamepad_UpdateClassicHealthHaptics();
    IN_Gamepad_PollActiveDevice(dt_sec);
    IN_Gamepad_StepHapticsHardware(dt_sec);
    IN_Gamepad_UpdateLightbar();
    IN_Gamepad_UpdateAdaptiveTriggers();
}

void IN_Gamepad_EnumDevices(void (*sink)(int index, const char *name, void *ctx), void *ctx)
{
    if (!sink || !gp.sdl_subsystem_active)
        return;

    int count = 0;
    SDL_JoystickID *ids = SDL_GetJoysticks(&count);
    if (!ids || count <= 0) {
        SDL_free(ids);
        return;
    }

    for (int i = 0; i < count; i++) {
        const char *name = SDL_IsGamepad(ids[i])
            ? SDL_GetGamepadNameForID(ids[i])
            : SDL_GetJoystickNameForID(ids[i]);
        sink(i, (name && name[0]) ? name : "Unknown Controller", ctx);
    }

    SDL_free(ids);
}

#else // !USE_SDL

void IN_Gamepad_Init(void)
{
    IN_Gyro_Init(&gp.gyro);
    IN_Haptic_Reset(&gp.haptics);
    Q_strlcpy(gp.battery_label, "Unavailable", sizeof(gp.battery_label));
    IN_Gamepad_RegisterCvarsAndCmds();
}

void IN_Gamepad_Shutdown(void) {}

void IN_Gamepad_Frame(void)
{
    if (Com_IsHeadless())
        return;

    float dt_sec = 0.016f;
    if (gp.last_frame_ms != 0) {
        unsigned elapsed_ms = IN_BoundedElapsedMs(gp.last_frame_ms, com_eventTime, 100u);
        dt_sec = (float)(elapsed_ms > 0 ? elapsed_ms : 1u) * 0.001f;
    }
    gp.last_frame_ms = com_eventTime;

    if (cls.active != ACT_ACTIVATED) {
        IN_Gamepad_ResetState();
        return;
    }

    IN_Gamepad_UpdateClassicHealthHaptics();
    float lx = gp.synth_stick_active ? gp.synth_lx : 0.0f;
    float ly = gp.synth_stick_active ? gp.synth_ly : 0.0f;
    float rx = gp.synth_stick_active ? gp.synth_rx : 0.0f;
    float ry = gp.synth_stick_active ? gp.synth_ry : 0.0f;
    IN_Gamepad_BuildSampleFromAxes(lx, ly, rx, ry, dt_sec, false);
    in_haptic_params_t hp = IN_Gamepad_BuildHapticParams();
    IN_Haptic_Step(&gp.haptics, dt_sec, IN_Gamepad_IsGyroAimingActive(), gp.gyro.last_active_dps, &hp);
}

void IN_Gamepad_ResetState(void)
{
    IN_AdaptiveStick_Reset(&gp.look_stick_state);
    IN_FlickStick_Reset(&gp.flick_state);
    IN_SmoothTurn_Reset(&gp.smooth_yaw);
    IN_SmoothTurn_Reset(&gp.smooth_pitch);
    IN_Haptic_Reset(&gp.haptics);
    gp.gyro_hold_down = false;
    gp.gyro_ratchet_down = false;
    gp.pending_gyro_yaw_deg = 0.0f;
    gp.pending_gyro_pitch_deg = 0.0f;
    gp.direct_yaw_accum = 0.0f;
    gp.direct_pitch_accum = 0.0f;
    memset(&gp.sample, 0, sizeof(gp.sample));
    Key_ClearGamepadStates();
}

void IN_Gamepad_EnumDevices(void (*sink)(int index, const char *name, void *ctx), void *ctx)
{
    (void)sink;
    (void)ctx;
}

#endif // USE_SDL

void IN_Gamepad_Sample(in_gamepad_sample_t *out)
{
    if (!out)
        return;
    *out = gp.sample;
}

void IN_Gamepad_ConsumeDirectLook(float *out_yaw_deg, float *out_pitch_deg)
{
    if (out_yaw_deg)
        *out_yaw_deg = gp.direct_yaw_accum;
    if (out_pitch_deg)
        *out_pitch_deg = gp.direct_pitch_accum;
    gp.direct_yaw_accum = 0.0f;
    gp.direct_pitch_accum = 0.0f;
    gp.sample.direct_yaw_deg = 0.0f;
    gp.sample.direct_pitch_deg = 0.0f;
}

unsigned IN_Gamepad_GetTopologyGeneration(void)
{
    return gp.topology_generation;
}

const char *IN_Gamepad_GetPromptFamily(void)
{
    return gp.prompt_family;
}

void IN_Gamepad_GetTelemetry(in_gamepad_telemetry_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));

#if USE_SDL
    out->connected = (gp.gamepad != NULL || gp.joystick != NULL) || gp.synth_panel_active;
#else
    out->connected = gp.synth_panel_active;
#endif
    out->connected_count = gp.connected_count > 0 ? gp.connected_count : (gp.synth_panel_active ? 1 : 0);
    out->active_index = gp.active_index;
    Q_strlcpy(out->active_name, gp.active_name[0] ? gp.active_name : "No Controller", sizeof(out->active_name));
    Q_strlcpy(out->prompt_family, gp.prompt_family[0] ? gp.prompt_family : "xbox", sizeof(out->prompt_family));
    Q_strlcpy(out->battery_label, gp.battery_label[0] ? gp.battery_label : "Unknown", sizeof(out->battery_label));
    out->has_gyro = gp.has_gyro;
    out->has_accel = gp.has_accel;
    out->has_trigger_rumble = gp.has_trigger_rumble;
    out->has_led = gp.has_led;
    out->gyro_active = IN_Gamepad_IsGyroAimingActive();
    out->gyro_calibrating = gp.gyro.calibrating;
    out->gyro_calibrated = gp.gyro.bias_valid;
    out->gyro_cal_progress = IN_Gyro_GetCalibrationProgress(&gp.gyro);
    out->gyro_stability_dps = gp.gyro.stability_dps;
    out->gyro_yaw_dps = gp.gyro.last_yaw_dps;
    out->gyro_pitch_dps = gp.gyro.last_pitch_dps;
    out->left_x = gp.raw_lx;
    out->left_y = gp.raw_ly;
    out->right_x = gp.raw_rx;
    out->right_y = gp.raw_ry;
    out->left_trigger = gp.raw_lt;
    out->right_trigger = gp.raw_rt;
    out->deadzone_left = joy_deadzone_left ? Q_clipf(joy_deadzone_left->value, 0.0f, 0.90f) : 0.15f;
    out->deadzone_right = joy_deadzone_right ? Q_clipf(joy_deadzone_right->value, 0.0f, 0.90f) : 0.15f;
    out->outer_deadzone = joy_outer_deadzone ? Q_clipf(joy_outer_deadzone->value, 0.0f, 0.40f) : 0.05f;
    out->buttons_mask = gp.buttons_mask;
    for (int i = 0; i < 16; i++) {
        unsigned idx = gp.synth_panel_active ? (unsigned)i : ((gp.gyro_trace_pos + (unsigned)i) & 15u);
        out->gyro_trace[i] = gp.gyro_trace[idx];
    }
    out->handover_count = gp.handover.handover_count;
    out->twin_echoes_ignored = gp.handover.twin_echoes_ignored;
    out->low_battery_warning = gp.battery_notice.low_warning_active;
    out->rumble_low = gp.haptics.last_output.low_motor;
    out->rumble_high = gp.haptics.last_output.high_motor;
    out->rumble_lt = gp.haptics.last_output.left_trigger;
    out->rumble_rt = gp.haptics.last_output.right_trigger;
    out->rumble_dampen = gp.haptics.last_output.gyro_dampen_factor;
}

void IN_Gamepad_PrintStatus(void)
{
    in_stick_layout_t layout = joy_layout ? (in_stick_layout_t)Q_clip(joy_layout->integer, 0, 3) : IN_STICK_LAYOUT_MODERN;
    in_gyro_mode_t gmode = joy_gyro_mode ? (in_gyro_mode_t)Q_clip(joy_gyro_mode->integer, 0, 4) : IN_GYRO_MODE_OFF;

    Com_Printf("  gamepad enabled=%d sdl_active=%d connected=%d active=%s family=%s battery=%s low_bat=%d layout=%s auto_handover=%d handovers=%u twins_ignored=%u\n",
               in_gamepad ? in_gamepad->integer : 0,
               gp.sdl_subsystem_active ? 1 : 0,
               gp.connected_count,
               gp.active_name[0] ? gp.active_name : "none",
               gp.prompt_family[0] ? gp.prompt_family : "none",
               gp.battery_label,
               gp.battery_notice.low_warning_active ? 1 : 0,
               IN_StickLayout_Name(layout),
               (in_gamepadAutoHandover && in_gamepadAutoHandover->integer) ? 1 : 0,
               gp.handover.handover_count,
               gp.handover.twin_echoes_ignored);
    Com_Printf("  gamepad gyro mode=%s space=%s rws=%.2f has_gyro=%d has_accel=%d active=%d cal=%s stab=%.2f dps\n",
               IN_GyroMode_Name(gmode),
               (joy_gyro_space && joy_gyro_space->integer) ? "local" : "player",
               joy_gyro_sens ? joy_gyro_sens->value : 2.0f,
               gp.has_gyro ? 1 : 0,
               gp.has_accel ? 1 : 0,
               IN_Gamepad_IsGyroAimingActive() ? 1 : 0,
               gp.gyro.calibrating ? "calibrating" : (gp.gyro.bias_valid ? "calibrated" : "auto"),
               gp.gyro.stability_dps);
    Com_Printf("  gamepad haptics enabled=%d scale=%.2f triggers=%d audio_fb=%d gyro_dampen=%.2f out=(lo=%.2f hi=%.2f lt=%.2f rt=%.2f)\n",
               joy_rumble ? joy_rumble->integer : 0,
               joy_rumble_scale ? joy_rumble_scale->value : 1.0f,
               joy_trigger_rumble ? joy_trigger_rumble->integer : 0,
               joy_rumble_audio ? joy_rumble_audio->integer : 0,
               joy_rumble_gyro_dampen ? joy_rumble_gyro_dampen->value : 0.25f,
               gp.haptics.last_output.low_motor,
               gp.haptics.last_output.high_motor,
               gp.haptics.last_output.left_trigger,
               gp.haptics.last_output.right_trigger);
    if (gp.sample.active) {
        Com_Printf("  gamepad axes move=(%.2f, %.2f) look=(%.2f, %.2f) direct=(%.2f, %.2f) dz=(%.2f, %.2f) outer=%.2f boost=%.2fx\n",
                   gp.sample.move_forward, gp.sample.move_side,
                   gp.sample.look_yaw, gp.sample.look_pitch,
                   gp.sample.direct_yaw_deg, gp.sample.direct_pitch_deg,
                   joy_deadzone_left ? joy_deadzone_left->value : 0.15f,
                   joy_deadzone_right ? joy_deadzone_right->value : 0.15f,
                   joy_outer_deadzone ? joy_outer_deadzone->value : 0.05f,
                   joy_outer_boost ? joy_outer_boost->value : 1.6f);
    }
}
