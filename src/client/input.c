/*
Copyright (C) 1997-2001 Id Software, Inc.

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
// cl.input.c  -- builds an intended movement command to send to the server

#include "client.h"
#include "client/comp_mp.h"
#include "common/comp_policy.h"
#include "client/gamepad.h"
#include "client/input_policy.h"
#include "client/ui_modern.h"
#include "common/game_profile.h"
#include "q1/q1_client.h"
#include "q1/q1_csqc.h"
#include "ufoai/ufoai_bridge.h"
#include "shared/kmq2_game.h"
#include "common/crc.h"

static cvar_t    *cl_nodelta;
static cvar_t    *cl_maxpackets;
static cvar_t    *cl_packetdup;
static cvar_t    *cl_fuzzhack;
#if USE_DEBUG
static cvar_t    *cl_showpackets;
#endif
static cvar_t    *cl_instantpacket;
static cvar_t    *cl_batchcmds;

static cvar_t    *m_filter;
static cvar_t    *m_accel;
static cvar_t    *m_autosens;
static cvar_t    *m_cpi;

static cvar_t    *cl_mouseAccelStyle;
static cvar_t    *cl_mouseAccel;
static cvar_t    *cl_mouseAccelOffset;
static cvar_t    *cl_mouseAccelPower;
static cvar_t    *cl_mouseSensCap;
static cvar_t    *cl_mouseAccelDebug;
static cvar_t    *cl_showMouseRate;

static cvar_t    *cl_upspeed;
static cvar_t    *cl_forwardspeed;
static cvar_t    *cl_sidespeed;
static cvar_t    *cl_yawspeed;
static cvar_t    *cl_pitchspeed;
static cvar_t    *cl_run;
static cvar_t    *cl_crouch_toggle;
static cvar_t    *cl_sprint_toggle;
static cvar_t    *cl_autohop;
static cvar_t    *cl_smartjump;
static cvar_t    *cl_anglespeedkey;
static bool       cl_autohop_prev_jump_q2;
static bool       cl_autohop_prev_jump_q1;

static cvar_t    *freelook;
static cvar_t    *lookspring;
static cvar_t    *lookstrafe;
static cvar_t    *sensitivity;

static cvar_t    *m_pitch;
static cvar_t    *m_invert_y;
static cvar_t    *m_yaw;
static bool       m_invert_syncing;
static cvar_t    *m_forward;
static cvar_t    *m_side;

/*
===============================================================================

INPUT SUBSYSTEM

===============================================================================
*/

typedef struct {
    bool                        modified;
    bool                        mouse_initialized;
    bool                        pointer_mode_valid;
    bool                        pointer_in_window;
    bool                        retained_cursor_drawn;
    in_pointer_mode_t           pointer_mode;
    in_view_angle_filter_t      view_filter;
    in_mouse_coalesce_stats_t   mouse_coalesce;
    in_late_look_t              late_look;
    uint64_t                    last_late_look_us;
    int                         synth_dx;
    int                         synth_dy;
    bool                        synth_mouse_pending;
} in_state_t;

static in_state_t   input;

static cvar_t    *in_enable;
static cvar_t    *in_grab;
static cvar_t    *in_nograb;
static cvar_t    *in_mouseMode;
static cvar_t    *in_lateLook;
static cvar_t    *in_synthetic;

static void IN_DrainRawMouseMotion(void)
{
    int dx = 0, dy = 0;

    if (vid && vid->get_mouse_motion) {
        vid->get_mouse_motion(&dx, &dy);
    }
    input.synth_dx = 0;
    input.synth_dy = 0;
    input.synth_mouse_pending = false;
}

static void IN_UpdateMouseModeCvar(void)
{
    if (!in_mouseMode)
        return;

    const char *mode = "disabled";
    if (Com_IsHeadless()) {
        mode = "headless";
    } else if (input.mouse_initialized && in_enable && in_enable->integer) {
        if (vid && vid->get_mouse_mode) {
            const char *driver_mode = vid->get_mouse_mode();
            if (driver_mode && driver_mode[0])
                mode = driver_mode;
        } else if (vid && vid->name) {
            mode = vid->name;
        } else {
            mode = "active";
        }
    }

    Cvar_SetByVar(in_mouseMode, mode, FROM_CODE);
}

static bool IN_GameplayAllowsRelativeMouse(void)
{
    if (Com_GameIsUfoAI())
        return false;

    if (Com_IsHeadless())
        return false;

    if (!input.mouse_initialized || !in_enable || !in_enable->integer)
        return false;

    if (cls.active != ACT_ACTIVATED)
        return false;

    if (sv_paused && sv_paused->integer)
        return false;

    if (cls.state != ca_active)
        return false;

    if (in_grab && in_grab->integer >= 2) {
        if (cls.demo.playback && !Key_IsDown(K_SHIFT))
            return false;   // playing a demo (and not using freelook)

        if (cl.frame.ps.pmove.pm_type == PM_FREEZE)
            return false;   // spectator mode
    }

    return true;
}

in_pointer_owner_t IN_GetPointerOwner(void)
{
    if (Com_GameIsUfoAI() && !(cls.key_dest & KEY_CONSOLE)) {
        return IN_POINTER_MENU;
    }

    in_pointer_owner_inputs_t inputs = {
        .key_dest = (unsigned)cls.key_dest,
        .console_mask = KEY_CONSOLE,
        .menu_mask = KEY_MENU,
        .console_uses_absolute_pointer = true,
    };

    return IN_ResolvePointerOwner(inputs);
}

in_pointer_mode_t IN_GetPointerMode(void)
{
    bool headless = Com_IsHeadless();
    bool fullscreen = (r_config.flags & QVF_FULLSCREEN) != 0;
    bool focused = (cls.active == ACT_ACTIVATED);
    bool minimized = (cls.active == ACT_MINIMIZED);
    bool nograb = (in_nograb && in_nograb->integer != 0) ||
                  (in_grab && in_grab->integer <= 0);

    in_pointer_mode_inputs_t inputs = {
        .owner = IN_GetPointerOwner(),
        .fullscreen = fullscreen,
        .focused = focused,
        .minimized = minimized,
        .headless = headless,
        .nograb = nograb,
        .relative_available = IN_GameplayAllowsRelativeMouse(),
        .menu_hides_system_cursor = fullscreen,
        .pointer_in_window = input.pointer_in_window,
        .retained_ui = UI_Modern_OwnsPointer(),
        .retained_cursor_drawn = input.retained_cursor_drawn,
    };

    in_pointer_mode_t mode = IN_ResolvePointerMode(inputs);
    if (Com_GameIsUfoAI() && !(cls.key_dest & KEY_CONSOLE) &&
        !headless && focused && !minimized && input.pointer_in_window &&
        UFOAI_WantsCursorVisible()) {
        // UFO:AI renders its own tactical/UI software cursor inside the viewport.
        mode.show_system_cursor = false;
    }
    return mode;
}

void IN_NotifyPointerWindowState(bool in_window)
{
    if (input.pointer_in_window == in_window)
        return;

    input.pointer_in_window = in_window;
    if (!in_window)
        input.retained_cursor_drawn = false;
    in_pointer_mode_t next = IN_GetPointerMode();
    if (!input.pointer_mode_valid || !IN_PointerModeEqual(next, input.pointer_mode)) {
        IN_Activate();
    }
}

void IN_SetRetainedCursorDrawn(bool drawn)
{
    if (input.retained_cursor_drawn == drawn)
        return;

    input.retained_cursor_drawn = drawn;
    if (!input.pointer_mode_valid || !IN_PointerModeEqual(IN_GetPointerMode(), input.pointer_mode))
        IN_Activate();
}

bool IN_IsPointerInWindow(void)
{
    return input.pointer_in_window;
}

/*
============
IN_Activate
============
*/
void IN_Activate(void)
{
    in_pointer_mode_t mode = IN_GetPointerMode();
    bool was_relative = input.pointer_mode_valid && input.pointer_mode.relative_motion;

    if (!mode.report_absolute)
        input.retained_cursor_drawn = false;

    if (vid) {
        if (vid->apply_pointer_mode) {
            vid->apply_pointer_mode(&mode);
        } else if (vid->grab_mouse) {
            vid->grab_mouse(mode.relative_motion || (mode.confine_to_window && !mode.show_system_cursor));
        }

        if (vid->set_text_input) {
            vid->set_text_input(!Com_IsHeadless() && cls.active == ACT_ACTIVATED && Key_WantsTextInput());
        }
    }

    if (was_relative && !mode.relative_motion) {
        IN_DrainRawMouseMotion();
    }

    input.pointer_mode = mode;
    input.pointer_mode_valid = true;
    IN_UpdateMouseModeCvar();
}

/*
============
IN_Restart_f
============
*/
static void IN_Restart_f(void)
{
    IN_Shutdown();
    IN_Init();
}

/*
============
IN_Frame
============
*/
void IN_Frame(void)
{
    if (input.modified) {
        IN_Restart_f();
    }

    IN_Gamepad_Frame();
}

/*
================
IN_WarpMouse
================
*/
void IN_WarpMouse(int x, int y)
{
    if (Com_IsHeadless())
        return;

    in_pointer_mode_t mode = IN_GetPointerMode();
    if (!mode.drive_input || (!mode.relative_motion && mode.show_system_cursor))
        return;

    if (vid && vid->warp_mouse) {
        vid->warp_mouse(x, y);
    }
}

/*
============
IN_Shutdown
============
*/
void IN_Shutdown(void)
{
    if (in_enable) {
        in_enable->changed = NULL;
    }
    if (in_grab) {
        in_grab->changed = NULL;
    }
    if (in_nograb) {
        in_nograb->changed = NULL;
    }

    IN_Gamepad_Shutdown();

    if (vid && vid->shutdown_mouse) {
        vid->shutdown_mouse();
    }

    memset(&input, 0, sizeof(input));
    IN_ViewFilter_Init(&input.view_filter);
    IN_MouseCoalesce_Reset(&input.mouse_coalesce);
    IN_LateLook_Reset(&input.late_look);
    IN_UpdateMouseModeCvar();
}

static void in_changed_hard(cvar_t *self)
{
    input.modified = true;
}

static void in_changed_soft(cvar_t *self)
{
    IN_Activate();
}

/*
============
IN_Init
============
*/
void IN_Init(void)
{
    IN_ViewFilter_Init(&input.view_filter);

    in_enable = Cvar_Get("in_enable", "1", CVAR_ARCHIVE);
    in_enable->changed = in_changed_hard;

    in_grab = Cvar_Get("in_grab", "1", CVAR_ARCHIVE);
    in_grab->changed = in_changed_soft;

    in_nograb = Cvar_Get("in_nograb", "0", 0);
    in_nograb->changed = in_changed_soft;

    in_mouseMode = Cvar_Get("in_mouseMode", "disabled", CVAR_ROM);
    in_lateLook = Cvar_Get("in_lateLook", "0", CVAR_ARCHIVE);
    IN_MouseCoalesce_Reset(&input.mouse_coalesce);
    IN_LateLook_Reset(&input.late_look);

    if (Com_IsHeadless()) {
        Com_Printf("Headless mode: mouse and gamepad input grabbing disabled.\n");
        input.mouse_initialized = false;
    } else if (!in_enable->integer) {
        Com_Printf("Mouse input disabled.\n");
        input.mouse_initialized = false;
    } else if (!vid || !vid->init_mouse || !vid->init_mouse()) {
        Cvar_Set("in_enable", "0");
        input.mouse_initialized = false;
    } else {
        input.mouse_initialized = true;
    }

    IN_Gamepad_Init();
    IN_Activate();
}


/*
===============================================================================

KEY BUTTONS

Continuous button event tracking is complicated by the fact that two different
input sources (say, mouse button 1 and the control key) can both press the
same button, but the button should only be released when both of the
pressing keys have been released.

When a key event issues a button command (+forward, +attack, etc), it appends
its key number, timestamp, and generation tag so stale queued events cannot
re-arm or stick actions across focus loss or key rebinds.

state bit 0 is the current state of the key
state bit 1 is edge triggered on the up to down transition
state bit 2 is edge triggered on the down to up transition

===============================================================================
*/

typedef struct {
    int         down[2];        // key nums holding it down
    unsigned    downtime;       // msec timestamp
    unsigned    msec;           // msec down this frame
    int         state;
} kbutton_t;

static kbutton_t    in_klook;
static kbutton_t    in_mlook;
static kbutton_t    in_left, in_right, in_forward, in_back;
static kbutton_t    in_lookup, in_lookdown, in_moveleft, in_moveright;
static kbutton_t    in_strafe, in_speed, in_use, in_attack;
static kbutton_t    in_up, in_down;
// Kex stuff
static kbutton_t    in_holster;
// Kingpin +activate (maps to BUTTON_ACTIVATE == BIT(2) == BUTTON_HOLSTER)
static kbutton_t    in_activate;
static kbutton_t    in_gyro_hold;
static kbutton_t    in_gyro_off;

static kbutton_t *const in_all_buttons[] = {
    &in_klook, &in_mlook,
    &in_left, &in_right, &in_forward, &in_back,
    &in_lookup, &in_lookdown, &in_moveleft, &in_moveright,
    &in_strafe, &in_speed, &in_use, &in_attack,
    &in_up, &in_down, &in_holster, &in_activate,
    &in_gyro_hold, &in_gyro_off,
};

static int          in_impulse;
static q1_impulse_queue_t q1_impulse_queue;
static bool         in_crouch_toggled;
static bool         in_sprint_toggled;

static bool CL_ValidateInputCommandSource(int *out_key, bool *out_console_manual)
{
    const char *key_arg = Cmd_Argv(1);
    if (!key_arg[0]) {
        *out_key = -1;
        *out_console_manual = true;
        return true;
    }

    int parsed_key = 0;
    if (!IN_ParseSignedInputArg(key_arg, &parsed_key)) {
        return false;
    }

    const char *gen_arg = Cmd_Argv(3);
    if (gen_arg[0]) {
        in_generation_tag_t tag = IN_ParseGenerationTag(gen_arg);
        if (tag.tagged) {
            if (!tag.valid)
                return false;
            if (parsed_key > 0 && parsed_key < K_MAX_KEYS &&
                tag.value != Key_GetBindingGeneration(parsed_key)) {
                return false;
            }
        }
    }

    *out_key = parsed_key;
    *out_console_manual = false;
    return true;
}

static void KeyDown(kbutton_t *b)
{
    int k = 0;
    bool manual = false;

    if (!CL_ValidateInputCommandSource(&k, &manual))
        return;

    if (k == b->down[0] || k == b->down[1])
        return;        // repeating key

    if (!b->down[0])
        b->down[0] = k;
    else if (!b->down[1])
        b->down[1] = k;
    else {
        Com_WPrintf("Three keys down for a button!\n");
        return;
    }

    if (b->state & 1)
        return;        // still down

    // save timestamp
    unsigned parsed_time = 0;
    const char *time_arg = Cmd_Argv(2);
    if (time_arg[0] && IN_ParseUnsignedInputArg(time_arg, &parsed_time) && parsed_time != 0) {
        b->downtime = parsed_time;
    } else {
        b->downtime = com_eventTime - 100u;
    }

    b->state |= 1 + 2;    // down + impulse down
}

static void KeyUp(kbutton_t *b)
{
    int k = 0;
    bool manual = false;

    if (!CL_ValidateInputCommandSource(&k, &manual))
        return;

    if (manual) {
        // typed manually at the console, assume for unsticking, so clear all
        b->down[0] = b->down[1] = 0;
        b->state = 0;    // impulse up
        return;
    }

    if (!IN_RemoveHeldInputSource(b->down, k))
        return;        // key up without corresponding down (menu pass through)

    if (b->down[0] || b->down[1])
        return;        // some other key is still holding it down

    if (!(b->state & 1))
        return;        // still up (this should not happen)

    // save timestamp with wrap-safe bounded elapsed duration
    unsigned uptime = 0;
    const char *time_arg = Cmd_Argv(2);
    if (!time_arg[0] || !IN_ParseUnsignedInputArg(time_arg, &uptime) || uptime == 0) {
        b->msec = IN_SaturatingAddUnsigned(b->msec, 10u);
    } else {
        unsigned elapsed = IN_BoundedElapsedMs(b->downtime, uptime, 500u);
        b->msec = IN_SaturatingAddUnsigned(b->msec, elapsed);
    }

    b->state &= ~1;        // now up
}

static void KeyClear(kbutton_t *b)
{
    b->msec = 0;
    b->state &= ~2;        // clear impulses
    if (b->state & 1) {
        b->downtime = com_eventTime; // still down
    }
}

void CL_ClearKeyCommandInputState(void)
{
    for (size_t i = 0; i < q_countof(in_all_buttons); i++) {
        memset(in_all_buttons[i], 0, sizeof(*in_all_buttons[i]));
    }
    in_impulse = 0;
    Q1_ImpulseQueue_Clear(&q1_impulse_queue);
    in_crouch_toggled = false;
    in_sprint_toggled = false;
    IN_Gamepad_SetGyroHold(false);
    IN_Gamepad_SetGyroRatchet(false);

    if (CL_Wheel_IsOpen()) {
        CL_Wheel_Close(false);
    }
}

void CL_RemoveKeyCommandInputSource(int key)
{
    if (key == 0)
        return;

    for (size_t i = 0; i < q_countof(in_all_buttons); i++) {
        kbutton_t *b = in_all_buttons[i];
        if (IN_RemoveHeldInputSource(b->down, key) && !b->down[0] && !b->down[1]) {
            b->state &= ~1;
        }
    }
    IN_Gamepad_SetGyroHold((in_gyro_hold.state & 1) != 0);
    IN_Gamepad_SetGyroRatchet((in_gyro_off.state & 1) != 0);
}

void CL_ResetMouseInputState(uint32_t aux_mask)
{
    Key_ClearMouseStates(aux_mask);
    IN_DrainRawMouseMotion();
    IN_LateLook_Reset(&input.late_look);
    Vector2Clear(cl.mousemove);
    IN_ViewFilter_Reset(&input.view_filter, (in_view_angles_t){
        .pitch = cl.viewangles[PITCH],
        .yaw = cl.viewangles[YAW],
    });
}

void CL_ResetInputState(void)
{
    Key_ClearStates();
    IN_DrainRawMouseMotion();
    IN_LateLook_Reset(&input.late_look);
    Vector2Clear(cl.mousemove);
    IN_ViewFilter_Reset(&input.view_filter, (in_view_angles_t){
        .pitch = cl.viewangles[PITCH],
        .yaw = cl.viewangles[YAW],
    });
    IN_Gamepad_ResetState();
}

void CL_SuspendUsercmdInputSampling(void)
{
    IN_DrainRawMouseMotion();
    IN_LateLook_Reset(&input.late_look);
    Vector2Clear(cl.mousemove);
    IN_ViewFilter_Synchronize(&input.view_filter, (in_view_angles_t){
        .pitch = cl.viewangles[PITCH],
        .yaw = cl.viewangles[YAW],
    });
}

void IN_RecordMouseCoalesceBatch(uint32_t raw_reports, uint32_t coalesced_batches, uint64_t now_us)
{
    IN_MouseCoalesce_RecordPoll(&input.mouse_coalesce, raw_reports, coalesced_batches, now_us);
}

void IN_GetMouseCoalesceStats(in_mouse_coalesce_stats_t *out)
{
    if (!out)
        return;
    *out = input.mouse_coalesce;
}

static float autosens_x;
static float autosens_y;

static void IN_TransformRawDeltaToAngles(int dx, int dy, int msec,
                                         float *out_yaw_delta, float *out_pitch_delta,
                                         in_mouse_result_t *out_res)
{
    int style = cl_mouseAccelStyle ? Q_clip(cl_mouseAccelStyle->integer, 0, 2) : 0;
    float accel_val = (style == IN_ACCEL_STYLE_CLASSIC)
        ? (m_accel ? m_accel->value : 0.0f)
        : (cl_mouseAccel ? cl_mouseAccel->value : 0.0f);

    if (style == IN_ACCEL_STYLE_CLASSIC && m_accel) {
        Cvar_ClampValue(m_accel, 0.0f, 1.0f);
        accel_val = m_accel->value;
    }

    const float zoom_base_fov = Com_GameUsesQ1Runtime()
        ? q1_cl.fov_x
        : (cl.base_fov_x > 1.0f ? cl.base_fov_x : cl.fov_x);
    in_mouse_params_t params = {
        .style = style,
        .sensitivity = (sensitivity ? sensitivity->value : 3.0f) *
                       CL_CompMP_GetEffectiveSensScale(zoom_base_fov),
        .acceleration = accel_val,
        .accel_offset = cl_mouseAccelOffset ? cl_mouseAccelOffset->value : 0.0f,
        .accel_power = cl_mouseAccelPower ? cl_mouseAccelPower->value : 2.0f,
        .sensitivity_cap = cl_mouseSensCap ? cl_mouseSensCap->value : 0.0f,
        .counts_per_inch = m_cpi ? m_cpi->value : 0.0f,
        .fov_scale = 1.0f,
        .frame_msec = msec > 0 ? msec : 1,
    };

    in_mouse_result_t transformed = IN_TransformMouseMotion((float)dx, (float)dy, &params);
    float mx = transformed.x;
    float my = transformed.y;

    if (m_autosens && m_autosens->integer) {
        /* Use pre-zoom FOV when +zoom sensitivity scaling is already active to avoid double-scaling */
        const float fov_x = zoom_base_fov;
        const float fov_y = Com_GameUsesQ1Runtime()
            ? q1_cl.fov_y
            : ((cl.base_fov_x > 1.0f && fabsf(cl.fov_x - cl.base_fov_x) > 0.01f)
               ? V_CalcFov(cl.base_fov_x, 4, 3) : cl.fov_y);
        if (fov_x > 1.0f && fov_y > 1.0f) {
            mx = IN_FiniteOr(mx * fov_x * autosens_x, 0.0f);
            my = IN_FiniteOr(my * fov_y * autosens_y, 0.0f);
        }
    }

    float axis_mult = transformed.cpi_enabled
        ? IN_MouseCpiAxisMultiplier(params.counts_per_inch)
        : 1.0f;
    float yaw_scale = IN_FiniteOr(m_yaw ? m_yaw->value * axis_mult : 0.022f, 0.022f);
    float pitch_scale = IN_FiniteOr(m_pitch ? m_pitch->value * axis_mult : 0.022f, 0.022f);

    if (out_yaw_delta) *out_yaw_delta = IN_FiniteOr(-yaw_scale * mx, 0.0f);
    if (out_pitch_delta) *out_pitch_delta = IN_FiniteOr(pitch_scale * my, 0.0f);
    if (out_res) {
        transformed.x = mx;
        transformed.y = my;
        *out_res = transformed;
    }
}

void IN_LateLook_ApplyToView(float viewangles[3], float delta_pitch_offset, bool allow_presentation)
{
    if (!viewangles)
        return;

    bool live_mp_player = (cls.state == ca_active && !cls.demo.playback &&
                           cl.maxclients > 1 &&
                           cl.frame.ps.stats[STAT_SPECTATOR] == 0 &&
                           cl.frame.ps.pmove.pm_type != PM_SPECTATOR);
    bool enabled = (in_lateLook && in_lateLook->integer != 0) &&
                   CompPolicy_ClientAllows(COMP_ALLOW_LATE_LOOK, live_mp_player);
    bool mlooking = (in_mlook.state & 1) != 0;
    if (!enabled || !allow_presentation ||
        (cls.key_dest & (KEY_MENU | KEY_CONSOLE)) ||
        CL_Wheel_IsOpen() ||
        (in_strafe.state & 1) ||
        !(mlooking || (freelook && freelook->integer)) ||
        (lookstrafe && lookstrafe->integer && !mlooking) ||
        (Com_GameIsQ1() && Q1_CSQC_IsActive())) {
        return;
    }

    // Poll any freshly arrived raw mouse motion right before rendering without
    // mutating cl.viewangles or usercmd_t; the same pending delta is consumed
    // exactly once on the next CL_MouseMove so zero counts are lost or doubled.
    int dx = 0, dy = 0;
    bool got = false;
    if (vid && vid->get_mouse_motion && vid->get_mouse_motion(&dx, &dy) && (dx || dy)) {
        got = true;
    }
    if (input.synth_mouse_pending && (input.synth_dx || input.synth_dy)) {
        dx = IN_SaturatingAddInt(dx, input.synth_dx);
        dy = IN_SaturatingAddInt(dy, input.synth_dy);
        input.synth_dx = 0;
        input.synth_dy = 0;
        input.synth_mouse_pending = false;
        got = true;
    }
    if (got && (dx || dy)) {
        uint64_t now_us = Sys_Microseconds();
        int elapsed_msec = 8;
        if (input.last_late_look_us != 0 && now_us > input.last_late_look_us) {
            uint64_t diff_ms = (now_us - input.last_late_look_us) / 1000ULL;
            elapsed_msec = (int)Q_clip((int)diff_ms, 1, 100);
        }
        input.last_late_look_us = now_us;
        float dyaw = 0.0f, dpitch = 0.0f;
        IN_TransformRawDeltaToAngles(dx, dy, elapsed_msec, &dyaw, &dpitch, NULL);
        IN_LateLook_AccumulateRaw(&input.late_look, dyaw, dpitch);
    }

    float out_p = viewangles[PITCH];
    float out_y = viewangles[YAW];
    if (IN_LateLook_ApplyPresentation(&input.late_look, true, true,
                                      viewangles[PITCH], viewangles[YAW],
                                      delta_pitch_offset, &out_p, &out_y)) {
        viewangles[PITCH] = out_p;
        viewangles[YAW] = out_y;
        input.late_look.presentations_applied++;
    }
}

static void IN_KLookDown(void) { KeyDown(&in_klook); }
static void IN_KLookUp(void) { KeyUp(&in_klook); }

static inline void CL_CheckInstantPacket(void)
{
    if (cl_instantpacket->integer && cls.state == ca_active && !cls.demo.playback) {
        cl.sendPacketNow = true;
    }
}

static void IN_UpDown(void)
{
    KeyDown(&in_up);
    CL_CheckInstantPacket();
}
static void IN_UpUp(void)
{
    KeyUp(&in_up);
    CL_CheckInstantPacket();
}
static void IN_DownDown(void)
{
    bool was_down = (in_down.state & 1) != 0;
    KeyDown(&in_down);
    if (!was_down && (in_down.state & 1) && cl_crouch_toggle && cl_crouch_toggle->integer) {
        in_crouch_toggled = !in_crouch_toggled;
    }
    CL_CheckInstantPacket();
}
static void IN_DownUp(void)
{
    KeyUp(&in_down);
    CL_CheckInstantPacket();
}
static void IN_ToggleCrouch_f(void)
{
    in_crouch_toggled = !in_crouch_toggled;
    CL_CheckInstantPacket();
}
static void IN_ToggleSprint_f(void)
{
    in_sprint_toggled = !in_sprint_toggled;
}
static void IN_Turn180_f(void)
{
    IN_Gamepad_QueueSmoothYaw(180.0f, 0.0f);
}
static void IN_GyroHoldDown(void) { KeyDown(&in_gyro_hold); IN_Gamepad_SetGyroHold((in_gyro_hold.state & 1) != 0); }
static void IN_GyroHoldUp(void) { KeyUp(&in_gyro_hold); IN_Gamepad_SetGyroHold((in_gyro_hold.state & 1) != 0); }
static void IN_GyroOffDown(void) { KeyDown(&in_gyro_off); IN_Gamepad_SetGyroRatchet((in_gyro_off.state & 1) != 0); }
static void IN_GyroOffUp(void) { KeyUp(&in_gyro_off); IN_Gamepad_SetGyroRatchet((in_gyro_off.state & 1) != 0); }
static void IN_GyroResetHorizon_f(void)
{
    float pitch = IN_FiniteOr(cl.viewangles[PITCH] + cl.frame.ps.pmove.delta_angles[PITCH], 0.0f);
    IN_Gamepad_QueueHorizonReset(pitch);
}
static void IN_LeftDown(void) { KeyDown(&in_left); }
static void IN_LeftUp(void) { KeyUp(&in_left); }
static void IN_RightDown(void) { KeyDown(&in_right); }
static void IN_RightUp(void) { KeyUp(&in_right); }
static void IN_ForwardDown(void) { KeyDown(&in_forward); }
static void IN_ForwardUp(void) { KeyUp(&in_forward); }
static void IN_BackDown(void) { KeyDown(&in_back); }
static void IN_BackUp(void) { KeyUp(&in_back); }
static void IN_LookupDown(void) { KeyDown(&in_lookup); }
static void IN_LookupUp(void) { KeyUp(&in_lookup); }
static void IN_LookdownDown(void) { KeyDown(&in_lookdown); }
static void IN_LookdownUp(void) { KeyUp(&in_lookdown); }
static void IN_MoveleftDown(void) { KeyDown(&in_moveleft); }
static void IN_MoveleftUp(void) { KeyUp(&in_moveleft); }
static void IN_MoverightDown(void) { KeyDown(&in_moveright); }
static void IN_MoverightUp(void) { KeyUp(&in_moveright); }
static void IN_SpeedDown(void)
{
    bool was_down = (in_speed.state & 1) != 0;
    KeyDown(&in_speed);
    if (!was_down && (in_speed.state & 1) && cl_sprint_toggle && cl_sprint_toggle->integer) {
        in_sprint_toggled = !in_sprint_toggled;
    }
}
static void IN_SpeedUp(void) { KeyUp(&in_speed); }
static void IN_StrafeDown(void) { KeyDown(&in_strafe); }
static void IN_StrafeUp(void) { KeyUp(&in_strafe); }

static void IN_AttackDown(void)
{
    if (CL_Wheel_IsOpen())
        return;

    KeyDown(&in_attack);
    CL_CheckInstantPacket();
}

static void IN_AttackUp(void)
{
    KeyUp(&in_attack);
}

static void IN_UseDown(void)
{
    KeyDown(&in_use);
    CL_CheckInstantPacket();
}

static void IN_UseUp(void)
{
    KeyUp(&in_use);
}

static void IN_Impulse(void)
{
    int parsed = 0;
    if (IN_ParseSignedInputArg(Cmd_Argv(1), &parsed))
        in_impulse = parsed;
    else
        in_impulse = Q_atoi(Cmd_Argv(1));

    if (in_impulse) {
        Q1_ImpulseQueue_Push(&q1_impulse_queue, in_impulse);
    }
}

static void IN_CenterView(void)
{
    cl.viewangles[PITCH] = -cl.frame.ps.pmove.delta_angles[PITCH];
    IN_ViewFilter_Synchronize(&input.view_filter, (in_view_angles_t){
        .pitch = cl.viewangles[PITCH],
        .yaw = cl.viewangles[YAW],
    });
}

static void IN_MLookDown(void)
{
    KeyDown(&in_mlook);
}

static void IN_MLookUp(void)
{
    KeyUp(&in_mlook);

    if (!(in_mlook.state & 1) && !freelook->integer && lookspring->integer)
        IN_CenterView();
}

static void IN_HolsterDown(void) { KeyDown(&in_holster); }
static void IN_HolsterUp(void) { KeyUp(&in_holster); }

static void IN_ActivateDown(void)
{
    KeyDown(&in_activate);
    CL_CheckInstantPacket();
}

static void IN_ActivateUp(void)
{
    KeyUp(&in_activate);
}

static void IN_WheelDown(void)
{
    int k = 0;
    bool manual = false;
    if (!CL_ValidateInputCommandSource(&k, &manual))
        return;
    CL_Wheel_Open(false);
}

static void IN_WheelUp(void)
{
    int k = 0;
    bool manual = false;
    if (!CL_ValidateInputCommandSource(&k, &manual))
        return;
    CL_Wheel_Close(true);
}

static void IN_Wheel2Down(void)
{
    int k = 0;
    bool manual = false;
    if (!CL_ValidateInputCommandSource(&k, &manual))
        return;
    CL_Wheel_Open(true);
}

static void IN_Wheel2Up(void)
{
    int k = 0;
    bool manual = false;
    if (!CL_ValidateInputCommandSource(&k, &manual))
        return;
    CL_Wheel_Close(true);
}

static void IN_WeapNext(void)
{
    if (cl.game_api != Q2PROTO_GAME_RERELEASE) {
        CL_WeaponBar_NotifyClassicSwitch();
        Cbuf_AddText(&cmd_buffer, "weapnext\n");
        return;
    }

    CL_Wheel_WeapNext();
}

static void IN_WeapPrev(void)
{
    if (cl.game_api != Q2PROTO_GAME_RERELEASE) {
        CL_WeaponBar_NotifyClassicSwitch();
        Cbuf_AddText(&cmd_buffer, "weapprev\n");
        return;
    }

    CL_Wheel_WeapPrev();
}

/*
===============
CL_KeyState

Returns the fraction of the frame that the key was down
===============
*/
static float CL_KeyState(const kbutton_t *key)
{
    unsigned msec = key->msec;

    if (key->state & 1) {
        // still down (wrap-safe bounded elapsed duration)
        unsigned elapsed = IN_BoundedElapsedMs(key->downtime, com_eventTime, 500u);
        msec = IN_SaturatingAddUnsigned(msec, elapsed);
    }

    // special case for instant packet
    if (!cl.cmd.msec) {
        return (float)(key->state & 1);
    }

    return Q_clipf((float)msec / cl.cmd.msec, 0.0f, 1.0f);
}

//==========================================================================

/*
================
CL_MouseMove
================
*/
static void CL_MouseMove(int msec)
{
    int dx = 0, dy = 0;
    bool got_motion = false;

    if (cls.key_dest & (KEY_MENU | KEY_CONSOLE)) {
        IN_DrainRawMouseMotion();
        IN_LateLook_Reset(&input.late_look);
        return;
    }

    float late_yaw = 0.0f, late_pitch = 0.0f;
    bool had_late = IN_LateLook_ConsumeForCmd(&input.late_look, &late_yaw, &late_pitch);

    if (vid && vid->get_mouse_motion && vid->get_mouse_motion(&dx, &dy)) {
        got_motion = true;
    }

    if (input.synth_mouse_pending) {
        dx = IN_SaturatingAddInt(dx, input.synth_dx);
        dy = IN_SaturatingAddInt(dy, input.synth_dy);
        input.synth_dx = 0;
        input.synth_dy = 0;
        input.synth_mouse_pending = false;
        got_motion = true;
    }

    if (!got_motion && !had_late) {
        return;
    }

    if (Com_GameIsQ1() && cls.key_dest == KEY_GAME && (dx || dy) &&
        Q1_CSQC_IsActive() &&
        Q1_CSQC_InputEvent(Q1_IE_MOUSEDELTA, (float)dx, (float)dy, 0)) {
        return;
    }

    bool wheel_open = CL_Wheel_IsOpen();

    // always send input to wheel even if we didn't move
    if (wheel_open) {
        CL_Wheel_Input(dx, dy);
    }

    int filter_samples = 1;
    if (m_filter && m_filter->integer >= 1) {
        filter_samples = (m_filter->integer == 1)
            ? 2
            : Q_clip(m_filter->integer, 2, IN_VIEW_FILTER_MAX_SAMPLES);
    }

    in_view_angles_t current_angles = {
        .pitch = cl.viewangles[PITCH],
        .yaw = cl.viewangles[YAW],
    };
    in_view_angles_t work_angles = IN_ViewFilter_Begin(&input.view_filter, current_angles, filter_samples);

    if (had_late && !wheel_open) {
        work_angles.yaw = IN_FiniteOr(work_angles.yaw + late_yaw, work_angles.yaw);
        work_angles.pitch = IN_FiniteOr(work_angles.pitch + late_pitch, work_angles.pitch);
    }

    if (dx || dy) {
        int style = cl_mouseAccelStyle ? Q_clip(cl_mouseAccelStyle->integer, 0, 2) : 0;
        float accel_val = (style == IN_ACCEL_STYLE_CLASSIC)
            ? (m_accel ? m_accel->value : 0.0f)
            : (cl_mouseAccel ? cl_mouseAccel->value : 0.0f);

        if (style == IN_ACCEL_STYLE_CLASSIC && m_accel) {
            Cvar_ClampValue(m_accel, 0.0f, 1.0f);
            accel_val = m_accel->value;
        }

        const float zoom_base_fov = Com_GameUsesQ1Runtime()
            ? q1_cl.fov_x
            : (cl.base_fov_x > 1.0f ? cl.base_fov_x : cl.fov_x);
        in_mouse_params_t params = {
            .style = style,
            .sensitivity = (sensitivity ? sensitivity->value : 3.0f) *
                           CL_CompMP_GetEffectiveSensScale(zoom_base_fov),
            .acceleration = accel_val,
            .accel_offset = cl_mouseAccelOffset ? cl_mouseAccelOffset->value : 0.0f,
            .accel_power = cl_mouseAccelPower ? cl_mouseAccelPower->value : 2.0f,
            .sensitivity_cap = cl_mouseSensCap ? cl_mouseSensCap->value : 0.0f,
            .counts_per_inch = m_cpi ? m_cpi->value : 0.0f,
            .fov_scale = 1.0f,
            .frame_msec = msec > 0 ? msec : 1,
        };

        in_mouse_result_t transformed = IN_TransformMouseMotion((float)dx, (float)dy, &params);

        float mx = transformed.x;
        float my = transformed.y;

        if (m_autosens && m_autosens->integer) {
            const float fov_x = zoom_base_fov;
            const float fov_y = Com_GameUsesQ1Runtime()
                ? q1_cl.fov_y
                : ((cl.base_fov_x > 1.0f && fabsf(cl.fov_x - cl.base_fov_x) > 0.01f)
                   ? V_CalcFov(cl.base_fov_x, 4, 3) : cl.fov_y);
            if (fov_x > 1.0f && fov_y > 1.0f) {
                mx = IN_FiniteOr(mx * fov_x * autosens_x, 0.0f);
                my = IN_FiniteOr(my * fov_y * autosens_y, 0.0f);
            }
        }

        if (cl_showMouseRate && cl_showMouseRate->integer) {
            Com_Printf("mouse rate: %.4f (dx=%d dy=%d msec=%d)\n",
                       transformed.rate, dx, dy, params.frame_msec);
        }
        if (cl_mouseAccelDebug && cl_mouseAccelDebug->integer) {
            Com_Printf("mouse accel: style=%d rate=%.4f sens=%.4f cpi=%d out=(%.3f, %.3f)\n",
                       style, transformed.rate, transformed.effective_sensitivity,
                       transformed.cpi_enabled ? 1 : 0, mx, my);
        }

        float axis_mult = transformed.cpi_enabled
            ? IN_MouseCpiAxisMultiplier(params.counts_per_inch)
            : 1.0f;
        float yaw_scale = IN_FiniteOr(m_yaw->value * axis_mult, 0.022f);
        float pitch_scale = IN_FiniteOr(m_pitch->value * axis_mult, 0.022f);
        float side_scale = IN_FiniteOr(m_side->value, 1.0f);
        float forward_scale = IN_FiniteOr(m_forward->value, 1.0f);

        bool mlooking = (in_mlook.state & 1) != 0;

        // add mouse X/Y movement
        if ((in_strafe.state & 1) || (lookstrafe->integer && !mlooking)) {
            cl.mousemove[1] = IN_FiniteOr(cl.mousemove[1] + side_scale * mx, 0.0f);
        } else if (!wheel_open) {
            work_angles.yaw = IN_FiniteOr(work_angles.yaw - yaw_scale * mx, work_angles.yaw);
        }

        if ((mlooking || freelook->integer) && !(in_strafe.state & 1)) {
            if (!wheel_open) {
                work_angles.pitch = IN_FiniteOr(work_angles.pitch + pitch_scale * my, work_angles.pitch);
            }
        } else {
            cl.mousemove[0] = IN_FiniteOr(cl.mousemove[0] - forward_scale * my, 0.0f);
        }
    }

    in_view_angles_t visible_angles = IN_ViewFilter_End(&input.view_filter, work_angles);
    cl.viewangles[PITCH] = visible_angles.pitch;
    cl.viewangles[YAW] = visible_angles.yaw;
}

static void CL_GamepadMove(vec2_t move)
{
    in_gamepad_sample_t pad;
    IN_Gamepad_Sample(&pad);
    if (!pad.active)
        return;

    if (cls.key_dest & (KEY_MENU | KEY_CONSOLE))
        return;

    float sidespeed = cl_sidespeed->value;
    float forwardspeed = cl_forwardspeed->value;
    bool blendo = Com_GameIsBlendo();

    if (blendo) {
        if (cl.frame.ps.stats[KMQ2_STAT_FREEZE] > 0)
            return;
        if (cl.frame.ps.stats[KMQ2_STAT_MOVESLOW] > 0) {
            sidespeed = 0.0f;
            forwardspeed *= 0.5f;
        }
    }

    bool speed_held = ((in_speed.state & 1) != 0) ||
                      (cl_sprint_toggle && cl_sprint_toggle->integer && in_sprint_toggled);
    float scale = (!blendo && (speed_held ^ (cl_run->integer != 0))) ? 2.0f : 1.0f;
    move[0] = IN_FiniteOr(move[0] + pad.move_forward * forwardspeed * scale, move[0]);
    move[1] = IN_FiniteOr(move[1] + pad.move_side * sidespeed * scale, move[1]);
}

static void CL_GamepadLook(int msec)
{
    in_gamepad_sample_t pad;
    IN_Gamepad_Sample(&pad);

    float direct_yaw = 0.0f;
    float direct_pitch = 0.0f;
    IN_Gamepad_ConsumeDirectLook(&direct_yaw, &direct_pitch);

    if (!pad.active && direct_yaw == 0.0f && direct_pitch == 0.0f)
        return;

    if (cls.key_dest & (KEY_MENU | KEY_CONSOLE))
        return;

    if (CL_Wheel_IsOpen()) {
        if (pad.wheel_active) {
            CL_Wheel_GamepadInput(pad.wheel_x, pad.wheel_y);
        }
        return;
    }

    float dt = (msec > 0 ? (float)msec : 0.0f) * 0.001f;
    float yaw_delta = (dt > 0.0f) ? (pad.look_yaw * pad.yaw_speed * dt) : 0.0f;
    float pitch_delta = (dt > 0.0f) ? (pad.look_pitch * pad.pitch_speed * dt) : 0.0f;
    if (pad.invert_pitch)
        pitch_delta = -pitch_delta;

    if (m_autosens && m_autosens->integer) {
        const float fov_x = Com_GameUsesQ1Runtime() ? q1_cl.fov_x : cl.fov_x;
        const float fov_y = Com_GameUsesQ1Runtime() ? q1_cl.fov_y : cl.fov_y;
        if (fov_x > 1.0f && fov_y > 1.0f) {
            yaw_delta *= fov_x * autosens_x;
            pitch_delta *= fov_y * autosens_y;
        }
    }

    // Direct degree deltas (gravity-aligned RWS gyro, Flick Stick, smooth 180, horizon reset)
    yaw_delta += direct_yaw;
    pitch_delta += direct_pitch;

    cl.viewangles[YAW] = IN_FiniteOr(cl.viewangles[YAW] - yaw_delta, cl.viewangles[YAW]);
    cl.viewangles[PITCH] = IN_FiniteOr(cl.viewangles[PITCH] + pitch_delta, cl.viewangles[PITCH]);
}

/*
================
CL_AdjustAngles

Moves the local angle positions
================
*/
static void CL_AdjustAngles(int msec)
{
    float speed;

    if (in_speed.state & 1)
        speed = msec * cl_anglespeedkey->value * 0.001f;
    else
        speed = msec * 0.001f;

    if (!(in_strafe.state & 1)) {
        cl.viewangles[YAW] -= speed * cl_yawspeed->value * CL_KeyState(&in_right);
        cl.viewangles[YAW] += speed * cl_yawspeed->value * CL_KeyState(&in_left);
    }
    if (in_klook.state & 1) {
        cl.viewangles[PITCH] -= speed * cl_pitchspeed->value * CL_KeyState(&in_forward);
        cl.viewangles[PITCH] += speed * cl_pitchspeed->value * CL_KeyState(&in_back);
    }

    cl.viewangles[PITCH] -= speed * cl_pitchspeed->value * CL_KeyState(&in_lookup);
    cl.viewangles[PITCH] += speed * cl_pitchspeed->value * CL_KeyState(&in_lookdown);
}

/*
================
CL_BaseMove

Build the intended movement vector
================
*/
static void CL_BaseMove(vec2_t move)
{
    float sidespeed = cl_sidespeed->value;
    float forwardspeed = cl_forwardspeed->value;
    bool blendo = Com_GameIsBlendo();

    if (blendo) {
        if (cl.frame.ps.stats[KMQ2_STAT_FREEZE] > 0)
            return;
        if (cl.frame.ps.stats[KMQ2_STAT_MOVESLOW] > 0) {
            sidespeed = 0.0f;
            forwardspeed *= 0.5f;
        }
    }

    if (in_strafe.state & 1) {
        move[1] += sidespeed * CL_KeyState(&in_right);
        move[1] -= sidespeed * CL_KeyState(&in_left);
    }

    move[1] += sidespeed * CL_KeyState(&in_moveright);
    move[1] -= sidespeed * CL_KeyState(&in_moveleft);

    if (!(in_klook.state & 1)) {
        move[0] += forwardspeed * CL_KeyState(&in_forward);
        move[0] -= forwardspeed * CL_KeyState(&in_back);
    }

    // adjust for speed key / running (disabled on Blendo Games profiles)
    bool speed_held = ((in_speed.state & 1) != 0) ||
                      (cl_sprint_toggle && cl_sprint_toggle->integer && in_sprint_toggled);
    if (!blendo && (speed_held ^ (cl_run->integer != 0))) {
        Vector2Scale(move, 2, move);
    }

    CL_GamepadMove(move);
}

static void CL_ClampSpeed(vec2_t move)
{
    /* Q1 family allows 350*2 = 700 sidemove matching WinQuake +speed SR40 ratios;
     * Q1_SV_AirMove clamps wishspeed to sv_maxspeed (320). Q2 keeps 400. */
    const float speed = Com_GameUsesQ1Runtime() ? 700.0f : 400.0f;

    move[0] = Q_clipf(IN_FiniteOr(move[0], 0.0f), -speed, speed);
    move[1] = Q_clipf(IN_FiniteOr(move[1], 0.0f), -speed, speed);
}

static void CL_ClampPitch(void)
{
    float pitch, angle;

    cl.viewangles[PITCH] = IN_FiniteOr(cl.viewangles[PITCH], 0.0f);
    cl.viewangles[YAW] = IN_FiniteOr(cl.viewangles[YAW], 0.0f);
    cl.viewangles[ROLL] = IN_FiniteOr(cl.viewangles[ROLL], 0.0f);

    pitch = IN_FiniteOr(cl.frame.ps.pmove.delta_angles[PITCH], 0.0f);
    angle = cl.viewangles[PITCH] + pitch;

    angle = fmodf(angle, 360.0f);
    if (angle < -180.0f)
        angle += 360.0f;
    if (angle > 180.0f)
        angle -= 360.0f;

    angle = Q_clipf(angle, -89.0f, 89.0f);
    cl.viewangles[PITCH] = angle - pitch;

    if (Com_GameIsBlendo() && cl.frame.ps.stats[KMQ2_STAT_VL_ON] > 0) {
        float yaw = fmodf(IN_FiniteOr(cl.frame.ps.pmove.delta_angles[YAW], 0.0f), 360.0f);
        if (yaw < 0.0f)
            yaw += 360.0f;

        float ymin = (float)(cl.frame.ps.stats[KMQ2_STAT_VL_BASE] - cl.frame.ps.stats[KMQ2_STAT_VL_RANGE]);
        float ymax = (float)(cl.frame.ps.stats[KMQ2_STAT_VL_BASE] + cl.frame.ps.stats[KMQ2_STAT_VL_RANGE]);

        if (cl.viewangles[YAW] + yaw > ymax)
            cl.viewangles[YAW] = ymax - yaw;
        else if (cl.viewangles[YAW] + yaw < ymin)
            cl.viewangles[YAW] = ymin - yaw;
    }
}

/*
=================
CL_UpdateCmd

Updates msec, angles and builds interpolated movement vector for local prediction.
Doesn't touch command forward/side/upmove, these are filled by CL_FinalizeCmd.
=================
*/
void CL_UpdateCmd(int msec)
{
    Vector2Clear(cl.localmove);

    if (cls.state != ca_active || sv_paused->integer) {
        CL_SuspendUsercmdInputSampling();
        return;
    }

    // add to milliseconds of time to apply the move
    cl.cmd.msec += msec;

    // adjust viewangles
    CL_AdjustAngles(msec);
    CL_GamepadLook(msec);

    // get basic movement from keyboard + gamepad, including jump/crouch
    CL_BaseMove(cl.localmove);
    if (in_up.state & 3) {
        bool autohop_on = (cl_autohop && cl_autohop->integer != 0);
        bool policy_ok = (cl.maxclients <= 1);
        bool onground = (cl.frame.ps.pmove.pm_flags & PMF_ON_GROUND) != 0;
        bool inwater = (cl.refdef.rdflags & RDF_UNDERWATER) != 0;
        /* Preview jump bit for local prediction without mutating cl_autohop_prev_jump_q2
         * (state transitions happen strictly once per finalized command in CL_FinalizeCmd). */
        if (IN_AutoHop_ShouldEmitJump(autohop_on, true, policy_ok,
                                      onground, inwater, cl_autohop_prev_jump_q2)) {
            cl.cmd.buttons |= BUTTON_JUMP;
        }
    }
    if ((in_down.state & 3) || in_crouch_toggled)
        cl.cmd.buttons |= BUTTON_CROUCH;

    // allow mice to add to the move
    CL_MouseMove(msec);

    // add accumulated mouse forward/side movement
    cl.localmove[0] += cl.mousemove[0];
    cl.localmove[1] += cl.mousemove[1];

    // clamp to server defined max speed
    CL_ClampSpeed(cl.localmove);

    CL_ClampPitch();

    cl.cmd.angles[0] = IN_FiniteAngleForShort(cl.viewangles[0]);
    cl.cmd.angles[1] = IN_FiniteAngleForShort(cl.viewangles[1]);
    cl.cmd.angles[2] = IN_FiniteAngleForShort(cl.viewangles[2]);
}

void CL_GetLiveInputState(float *out_forward, float *out_side, int *out_buttons)
{
    if (out_forward)
        *out_forward = cl.localmove[0];
    if (out_side)
        *out_side = cl.localmove[1];
    if (out_buttons) {
        int buttons = cl.cmd.buttons;
        if ((in_attack.state & 3) && CL_Wheel_AllowAttack())
            buttons |= BUTTON_ATTACK;
        if (in_use.state & 3)
            buttons |= BUTTON_USE;
        if (in_up.state & 3)
            buttons |= BUTTON_JUMP;
        if ((in_down.state & 3) || in_crouch_toggled)
            buttons |= BUTTON_CROUCH;
        *out_buttons = buttons;
    }
}

static void m_pitch_changed(cvar_t *self)
{
    if (m_invert_syncing || !m_invert_y)
        return;
    m_invert_syncing = true;
    Cvar_SetByVar(m_invert_y, self->value < 0.0f ? "1" : "0", FROM_CODE);
    m_invert_syncing = false;
}

static void m_invert_y_changed(cvar_t *self)
{
    if (m_invert_syncing || !m_pitch)
        return;
    float mag = fabsf(IN_FiniteOr(m_pitch->value, 0.022f));
    if (mag < 0.0001f)
        mag = 0.022f;
    float target = self->integer ? -mag : mag;
    m_invert_syncing = true;
    Cvar_SetByVar(m_pitch, va("%g", target), FROM_CODE);
    m_invert_syncing = false;
}

static void m_autosens_changed(cvar_t *self)
{
    float fov;

    if (self->value > 90.0f && self->value <= 179.0f)
        fov = self->value;
    else
        fov = 90.0f;

    autosens_x = 1.0f / fov;
    autosens_y = 1.0f / V_CalcFov(fov, 4, 3);
}

static const char *IN_PointerOwnerName(in_pointer_owner_t owner)
{
    switch (owner) {
    case IN_POINTER_CONSOLE: return "console";
    case IN_POINTER_MENU:    return "menu";
    case IN_POINTER_GAMEPLAY:
    default:                 return "gameplay";
    }
}

static void IN_InputStats_f(void)
{
    const in_mouse_coalesce_stats_t *st = &input.mouse_coalesce;
    double ratio = st->coalesced_batches > 0
        ? (double)st->raw_reports / (double)st->coalesced_batches
        : 1.0;

    Com_Printf("fnTech2 input stats:\n");
    Com_Printf("  mouse_coalesce raw_reports=%llu coalesced_batches=%llu ratio=%.2fx polls=%llu peak_per_poll=%u last_poll=%u est_hz=%.0f\n",
               (unsigned long long)st->raw_reports,
               (unsigned long long)st->coalesced_batches,
               ratio,
               (unsigned long long)st->polls,
               st->peak_reports_per_poll,
               st->last_poll_reports,
               st->est_poll_hz);
    Com_Printf("  late_look enabled=%d pending=%d offset=(yaw=%.3f, pitch=%.3f) presentations=%llu cmds_consumed=%llu\n",
               (in_lateLook && in_lateLook->integer) ? 1 : 0,
               input.late_look.has_pending ? 1 : 0,
               input.late_look.pending_yaw_deg,
               input.late_look.pending_pitch_deg,
               (unsigned long long)input.late_look.presentations_applied,
               (unsigned long long)input.late_look.cmds_consumed);
    IN_Gamepad_PrintStatus();
}

static void IN_InputStatus_f(void)
{
    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    in_pointer_owner_t owner = IN_GetPointerOwner();
    in_pointer_mode_t mode = IN_GetPointerMode();

    Com_Printf("fnTech2 input status:\n");
    Com_Printf("  profile=%s state=%d active=%d key_dest=%u fullscreen=%d headless=%d\n",
               prof ? prof->key : "unknown",
               (int)cls.state, (int)cls.active, (unsigned)cls.key_dest,
               (r_config.flags & QVF_FULLSCREEN) ? 1 : 0,
               Com_IsHeadless() ? 1 : 0);
    Com_Printf("  video=%s mouse_mode=%s native_text=%d text_input=%d in_window=%d\n",
               (vid && vid->name) ? vid->name : "none",
               in_mouseMode ? in_mouseMode->string : "uninitialized",
               (vid && vid->native_text_input) ? 1 : 0,
               (!Com_IsHeadless() && cls.active == ACT_ACTIVATED && Key_WantsTextInput()) ? 1 : 0,
               input.pointer_in_window ? 1 : 0);
    Com_Printf("  pointer owner=%s drive=%d abs=%d rel=%d confine=%d cursor=%d recenter=%d\n",
               IN_PointerOwnerName(owner),
               mode.drive_input ? 1 : 0,
               mode.report_absolute ? 1 : 0,
               mode.relative_motion ? 1 : 0,
               mode.confine_to_window ? 1 : 0,
               mode.show_system_cursor ? 1 : 0,
               mode.recenter_pointer ? 1 : 0);
    Com_Printf("  cvars in_enable=%d in_grab=%d in_nograb=%d sens=%.3f style=%d m_accel=%.3f cl_mouseAccel=%.3f m_cpi=%.1f m_filter=%d m_autosens=%d\n",
               in_enable ? in_enable->integer : 0,
               in_grab ? in_grab->integer : 0,
               in_nograb ? in_nograb->integer : 0,
               sensitivity ? sensitivity->value : 0.0f,
               cl_mouseAccelStyle ? cl_mouseAccelStyle->integer : 0,
               m_accel ? m_accel->value : 0.0f,
               cl_mouseAccel ? cl_mouseAccel->value : 0.0f,
               m_cpi ? m_cpi->value : 0.0f,
               m_filter ? m_filter->integer : 0,
               m_autosens ? m_autosens->integer : 0);
    Com_Printf("  keys anykeydown=%d forward=%d back=%d left=%d right=%d attack=%d jump=%d crouch=%d mlook=%d\n",
               Key_AnyKeyDown(),
               in_forward.state & 1, in_back.state & 1,
               in_moveleft.state & 1, in_moveright.state & 1,
               in_attack.state & 1, in_up.state & 1, in_down.state & 1,
               in_mlook.state & 1);
    Com_Printf("  viewangles=(%.2f, %.2f, %.2f) last_cmd=(msec=%u buttons=%u fwd=%.1f side=%.1f)\n",
               cl.viewangles[0], cl.viewangles[1], cl.viewangles[2],
               (unsigned)cl.cmds[cl.cmdNumber & CMD_MASK].msec,
               (unsigned)cl.cmds[cl.cmdNumber & CMD_MASK].buttons,
               (double)cl.cmds[cl.cmdNumber & CMD_MASK].forwardmove,
               (double)cl.cmds[cl.cmdNumber & CMD_MASK].sidemove);
    IN_Gamepad_PrintStatus();
}

static void IN_Synthesize_f(void)
{
    if (!in_synthetic || !in_synthetic->integer) {
        Com_Printf("in_synthesize requires +set in_synthetic 1 on the command line.\n");
        return;
    }

    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: in_synthesize <key|char|mouse|abs|enter|leave|reset|reset_mouse|gamepad|gyro|haptic> ...\n");
        return;
    }

    const char *sub = Cmd_Argv(1);
    if (!Q_stricmp(sub, "key")) {
        if (Cmd_Argc() < 4) {
            Com_Printf("Usage: in_synthesize key <keyname> <down|up>\n");
            return;
        }
        int keynum = Key_StringToKeynum(Cmd_Argv(2));
        if (keynum < 0) {
            Com_Printf("in_synthesize: unknown key \"%s\"\n", Cmd_Argv(2));
            return;
        }
        const char *state = Cmd_Argv(3);
        bool down = (!Q_stricmp(state, "down") || !Q_stricmp(state, "1"));
        Key_SyntheticEvent2((unsigned)keynum, down, com_eventTime);
        return;
    }

    if (!Q_stricmp(sub, "char")) {
        if (Cmd_Argc() < 3) {
            Com_Printf("Usage: in_synthesize char <text>\n");
            return;
        }
        const char *text = Cmd_ArgsFrom(2);
        for (const char *p = text; *p; p++) {
            Key_CharEvent((unsigned char)*p);
        }
        return;
    }

    if (!Q_stricmp(sub, "mouse")) {
        int dx = 0, dy = 0;
        if (Cmd_Argc() < 4 ||
            !IN_ParseSignedInputArg(Cmd_Argv(2), &dx) ||
            !IN_ParseSignedInputArg(Cmd_Argv(3), &dy)) {
            Com_Printf("Usage: in_synthesize mouse <dx> <dy>\n");
            return;
        }
        input.synth_dx = IN_SaturatingAddInt(input.synth_dx, dx);
        input.synth_dy = IN_SaturatingAddInt(input.synth_dy, dy);
        input.synth_mouse_pending = true;
        return;
    }

    if (!Q_stricmp(sub, "abs")) {
        int x = 0, y = 0;
        if (Cmd_Argc() < 4 ||
            !IN_ParseSignedInputArg(Cmd_Argv(2), &x) ||
            !IN_ParseSignedInputArg(Cmd_Argv(3), &y)) {
            Com_Printf("Usage: in_synthesize abs <x> <y>\n");
            return;
        }
        int pw = R_PhysicalWidth();
        int ph = R_PhysicalHeight();
        in_pointer_pos_t pos = IN_ProjectPointerToDrawable(
            x, y, pw, ph, pw, ph);
        bool in_bounds = IN_PointerInBounds(
            pos.x - r_config.crop_x, pos.y - r_config.crop_y,
            r_config.width, r_config.height);
        IN_NotifyPointerWindowState(in_bounds);
        UI_MouseEvent(pos.x, pos.y);
        return;
    }

    if (!Q_stricmp(sub, "enter")) {
        IN_NotifyPointerWindowState(true);
        UI_MouseEnter();
        return;
    }

    if (!Q_stricmp(sub, "leave")) {
        IN_NotifyPointerWindowState(false);
        UI_MouseLeave();
        return;
    }

    if (!Q_stricmp(sub, "reset")) {
        CL_ResetInputState();
        return;
    }

    if (!Q_stricmp(sub, "reset_mouse")) {
        unsigned mask = 0;
        if (Cmd_Argc() >= 3) {
            IN_ParseUnsignedInputArg(Cmd_Argv(2), &mask);
        }
        CL_ResetMouseInputState((uint32_t)mask);
        return;
    }

    if (!Q_stricmp(sub, "gamepad")) {
        if (Cmd_Argc() >= 3 && !Q_stricmp(Cmd_Argv(2), "clear")) {
            IN_Gamepad_ClearSynthetic();
            return;
        }
        if (Cmd_Argc() < 6) {
            Com_Printf("Usage: in_synthesize gamepad <lx> <ly> <rx> <ry> | clear\n");
            return;
        }
        float lx = (float)atof(Cmd_Argv(2));
        float ly = (float)atof(Cmd_Argv(3));
        float rx = (float)atof(Cmd_Argv(4));
        float ry = (float)atof(Cmd_Argv(5));
        IN_Gamepad_InjectSyntheticStick(lx, ly, rx, ry);
        return;
    }

    if (!Q_stricmp(sub, "gyro")) {
        if (Cmd_Argc() < 9) {
            Com_Printf("Usage: in_synthesize gyro <gx> <gy> <gz> <ax> <ay> <az> <dt_ms>\n");
            return;
        }
        float gyro[3] = { (float)atof(Cmd_Argv(2)), (float)atof(Cmd_Argv(3)), (float)atof(Cmd_Argv(4)) };
        float accel[3] = { (float)atof(Cmd_Argv(5)), (float)atof(Cmd_Argv(6)), (float)atof(Cmd_Argv(7)) };
        float dt_sec = Q_clipf((float)atof(Cmd_Argv(8)) * 0.001f, 0.001f, 0.1f);
        IN_Gamepad_InjectSyntheticGyro(gyro, accel, dt_sec);
        return;
    }

    if (!Q_stricmp(sub, "pad_state")) {
        if (Cmd_Argc() < 6) {
            Com_Printf("Usage: in_synthesize pad_state <lt> <rt> <buttons_hex> <gyro_dps> [family]\n");
            return;
        }
        float lt = (float)atof(Cmd_Argv(2));
        float rt = (float)atof(Cmd_Argv(3));
        uint32_t mask = (uint32_t)strtoul(Cmd_Argv(4), NULL, 0);
        float gdps = (float)atof(Cmd_Argv(5));
        const char *fam = (Cmd_Argc() >= 7) ? Cmd_Argv(6) : NULL;
        IN_Gamepad_InjectSyntheticPanel(lt, rt, mask, gdps, fam);
        return;
    }

    if (!Q_stricmp(sub, "haptic")) {
        const char *kind = Cmd_Argc() >= 3 ? Cmd_Argv(2) : "muzzle";
        if (!Q_stricmp(kind, "muzzle")) {
            IN_Gamepad_HapticMuzzleFlash(MZ_RAILGUN, false);
        } else if (!Q_stricmp(kind, "explosion")) {
            IN_Gamepad_HapticExplosion(120.0f, 640.0f, 1.0f);
        } else if (!Q_stricmp(kind, "damage")) {
            IN_Gamepad_HapticDamage(30.0f, -0.8f);
        } else if (!Q_stricmp(kind, "landing")) {
            IN_Gamepad_HapticLanding(0.75f);
        } else {
            IN_Gamepad_HapticAudioEnvelope(0.8f, 0.5f, 1.0f, 150);
        }
        return;
    }

    Com_Printf("in_synthesize: unknown action \"%s\"\n", sub);
}

static const cmdreg_t c_input[] = {
    { "centerview", IN_CenterView },
    { "+moveup", IN_UpDown },
    { "-moveup", IN_UpUp },
    { "+movedown", IN_DownDown },
    { "-movedown", IN_DownUp },
    { "+left", IN_LeftDown },
    { "-left", IN_LeftUp },
    { "+right", IN_RightDown },
    { "-right", IN_RightUp },
    { "+forward", IN_ForwardDown },
    { "-forward", IN_ForwardUp },
    { "+back", IN_BackDown },
    { "-back", IN_BackUp },
    { "+lookup", IN_LookupDown },
    { "-lookup", IN_LookupUp },
    { "+lookdown", IN_LookdownDown },
    { "-lookdown", IN_LookdownUp },
    { "+strafe", IN_StrafeDown },
    { "-strafe", IN_StrafeUp },
    { "+moveleft", IN_MoveleftDown },
    { "-moveleft", IN_MoveleftUp },
    { "+moveright", IN_MoverightDown },
    { "-moveright", IN_MoverightUp },
    { "+speed", IN_SpeedDown },
    { "-speed", IN_SpeedUp },
    { "+attack", IN_AttackDown },
    { "-attack", IN_AttackUp },
    { "+jump", IN_UpDown },
    { "-jump", IN_UpUp },
    { "+attack2", IN_HolsterDown },
    { "-attack2", IN_HolsterUp },
    { "+use", IN_UseDown },
    { "-use", IN_UseUp },
    { "impulse", IN_Impulse },
    { "+klook", IN_KLookDown },
    { "-klook", IN_KLookUp },
    { "+mlook", IN_MLookDown },
    { "-mlook", IN_MLookUp },
    { "in_restart", IN_Restart_f },
    { "inputstatus", IN_InputStatus_f },
    { "inputStats", IN_InputStats_f },
    { "in_synthesize", IN_Synthesize_f },
    // Kex stuff
    { "+holster", IN_HolsterDown },
    { "-holster", IN_HolsterUp },
    // Kingpin activate/interact key
    { "+activate", IN_ActivateDown },
    { "-activate", IN_ActivateUp },
    { "+wheel", IN_WheelDown },
    { "-wheel", IN_WheelUp },
    { "+wheel2", IN_Wheel2Down },
    { "-wheel2", IN_Wheel2Up },
    { "cl_weapnext", IN_WeapNext },
    { "cl_weapprev", IN_WeapPrev },
    { "togglecrouch", IN_ToggleCrouch_f },
    { "togglesprint", IN_ToggleSprint_f },
    { "turn180", IN_Turn180_f },
    { "+gyro", IN_GyroHoldDown },
    { "-gyro", IN_GyroHoldUp },
    { "+gyro_off", IN_GyroOffDown },
    { "-gyro_off", IN_GyroOffUp },
    { "joy_gyro_reset_horizon", IN_GyroResetHorizon_f },
    { NULL }
};

/*
============
CL_RegisterInput
============
*/
void CL_RegisterInput(void)
{
    Cmd_Register(c_input);

    cl_nodelta = Cvar_Get("cl_nodelta", "0", 0);
    cl_maxpackets = Cvar_Get("cl_maxpackets", "60", CVAR_ARCHIVE);
    cl_fuzzhack = Cvar_Get("cl_fuzzhack", "0", 0);
    cl_packetdup = Cvar_Get("cl_packetdup", "1", CVAR_ARCHIVE);
#if USE_DEBUG
    cl_showpackets = Cvar_Get("cl_showpackets", "0", 0);
#endif
    cl_instantpacket = Cvar_Get("cl_instantpacket", "1", CVAR_ARCHIVE);
    cl_batchcmds = Cvar_Get("cl_batchcmds", "1", 0);

    in_synthetic = Cvar_FindVar("in_synthetic");
    if (!in_synthetic)
        in_synthetic = Cvar_Get("in_synthetic", "0", CVAR_ROM);

    cl_upspeed = Cvar_Get("cl_upspeed", "200", 0);
    /* Profile policy applies TFOL (150) and Q1 runtime (cl_sidespeed 350). */
    cl_forwardspeed = Cvar_Get("cl_forwardspeed", "200", 0);
    cl_sidespeed = Cvar_Get("cl_sidespeed", "200", 0);
    cl_yawspeed = Cvar_Get("cl_yawspeed", "140", 0);
    cl_pitchspeed = Cvar_Get("cl_pitchspeed", "150", CVAR_CHEAT);
    cl_anglespeedkey = Cvar_Get("cl_anglespeedkey", "1.5", CVAR_CHEAT);
    cl_run = Cvar_Get("cl_run", "1", CVAR_ARCHIVE);
    cl_crouch_toggle = Cvar_Get("cl_crouch_toggle", "0", CVAR_ARCHIVE);
    cl_sprint_toggle = Cvar_Get("cl_sprint_toggle", "0", CVAR_ARCHIVE);
    cl_autohop = Cvar_Get("cl_autohop", "0", CVAR_ARCHIVE);
    cl_smartjump = Cvar_Get("cl_smartjump", "0", CVAR_ARCHIVE);

    freelook = Cvar_Get("freelook", "1", CVAR_ARCHIVE);
    lookspring = Cvar_Get("lookspring", "0", CVAR_ARCHIVE);
    lookstrafe = Cvar_Get("lookstrafe", "0", CVAR_ARCHIVE);
    sensitivity = Cvar_Get("sensitivity", "3", CVAR_ARCHIVE);

    m_pitch = Cvar_Get("m_pitch", "0.022", CVAR_ARCHIVE);
    m_invert_y = Cvar_Get("m_invert_y", m_pitch->value < 0.0f ? "1" : "0", CVAR_ARCHIVE);
    m_pitch->changed = m_pitch_changed;
    m_invert_y->changed = m_invert_y_changed;
    m_pitch_changed(m_pitch);
    m_yaw = Cvar_Get("m_yaw", "0.022", CVAR_ARCHIVE);
    m_forward = Cvar_Get("m_forward", "1", 0);
    m_side = Cvar_Get("m_side", "1", 0);
    m_filter = Cvar_Get("m_filter", "0", CVAR_ARCHIVE);
    m_accel = Cvar_Get("m_accel", "0", CVAR_ARCHIVE);
    m_autosens = Cvar_Get("m_autosens", "0", CVAR_ARCHIVE);
    m_autosens->changed = m_autosens_changed;
    m_autosens_changed(m_autosens);

    m_cpi = Cvar_Get("m_cpi", "0", CVAR_ARCHIVE);
    cl_mouseAccelStyle = Cvar_Get("cl_mouseAccelStyle", "0", CVAR_ARCHIVE);
    cl_mouseAccel = Cvar_Get("cl_mouseAccel", "0", CVAR_ARCHIVE);
    cl_mouseAccelOffset = Cvar_Get("cl_mouseAccelOffset", "0", CVAR_ARCHIVE);
    cl_mouseAccelPower = Cvar_Get("cl_mouseAccelPower", "2", CVAR_ARCHIVE);
    cl_mouseSensCap = Cvar_Get("cl_mouseSensCap", "0", CVAR_ARCHIVE);
    cl_mouseAccelDebug = Cvar_Get("cl_mouseAccelDebug", "0", 0);
    cl_showMouseRate = Cvar_Get("cl_showMouseRate", "0", 0);
}

/*
=================
CL_FinalizeCmd

Builds the actual movement vector for sending to server. Assumes that msec
and angles are already set for this frame by CL_UpdateCmd.
=================
*/
void CL_FinalizeCmd(void)
{
    vec2_t move;

    // command buffer ticks in sync with cl_maxfps
    Cbuf_Frame(&cmd_buffer);
    Cbuf_Frame(&cl_cmdbuf);

    if (cls.state != ca_active) {
        goto clear; // not talking to a server
    }

    if (sv_paused->integer) {
        goto clear;
    }

//
// figure button bits
//
    if ((in_attack.state & 3) && CL_Wheel_AllowAttack())
        cl.cmd.buttons |= BUTTON_ATTACK;
    if (in_use.state & 3)
        cl.cmd.buttons |= BUTTON_USE;
    if (in_holster.state & 3)
        cl.cmd.buttons |= BUTTON_HOLSTER;
    if (in_activate.state & 3)
        cl.cmd.buttons |= BUTTON_HOLSTER;
    if (in_up.state & 3) {
        bool autohop_on = (cl_autohop && cl_autohop->integer != 0);
        bool policy_ok = (cl.maxclients <= 1);
        bool onground = (cl.frame.ps.pmove.pm_flags & PMF_ON_GROUND) != 0;
        bool inwater = (cl.refdef.rdflags & RDF_UNDERWATER) != 0;
        bool emit = IN_AutoHop_ShouldEmitJump(autohop_on, true, policy_ok,
                                              onground, inwater, cl_autohop_prev_jump_q2);
        cl_autohop_prev_jump_q2 = emit;
        if (emit) {
            cl.cmd.buttons |= BUTTON_JUMP;
        }
    } else {
        cl_autohop_prev_jump_q2 = false;
    }
    if ((in_down.state & 3) || in_crouch_toggled)
        cl.cmd.buttons |= BUTTON_CROUCH;

    if (cls.key_dest == KEY_GAME && Key_AnyKeyDown()) {
        cl.cmd.buttons |= BUTTON_ANY;
    }

    if (cl.cmd.msec > 250) {
        cl.cmd.msec = 100;        // time was unreasonable
    }

    // rebuild the movement vector
    Vector2Clear(move);

    // get basic movement from keyboard + gamepad
    CL_BaseMove(move);

    // add mouse forward/side movement
    move[0] += cl.mousemove[0];
    move[1] += cl.mousemove[1];

    // clamp to server defined max speed
    CL_ClampSpeed(move);

    // store the movement vector
    cl.cmd.forwardmove = move[0];
    cl.cmd.sidemove = move[1];

    // update wheels and weapon bar before we save the cmd
    CL_Wheel_ApplyButtons();
    CL_Carousel_Input();

    // save this command off for prediction
    cl.cmdNumber++;
    cl.cmds[cl.cmdNumber & CMD_MASK] = cl.cmd;

clear:
    // clear pending cmd
    memset(&cl.cmd, 0, sizeof(cl.cmd));

    // clear all states
    cl.mousemove[0] = 0;
    cl.mousemove[1] = 0;

    in_attack.state &= ~2;
    in_use.state &= ~2;
    in_holster.state &= ~2;
    in_activate.state &= ~2;

    KeyClear(&in_right);
    KeyClear(&in_left);

    KeyClear(&in_moveright);
    KeyClear(&in_moveleft);

    KeyClear(&in_up);
    KeyClear(&in_down);

    KeyClear(&in_forward);
    KeyClear(&in_back);

    KeyClear(&in_lookup);
    KeyClear(&in_lookdown);

    in_impulse = 0;
}

void CL_Q1_SampleInput(vec3_t out_viewangles, float *out_forward, float *out_side,
                       float *out_up, int *out_buttons, int *out_impulse)
{
    if (out_viewangles) {
        VectorCopy(cl.viewangles, out_viewangles);
    }

    const usercmd_t *cmd = &cl.cmds[cl.cmdNumber & CMD_MASK];
    if (out_forward) *out_forward = cmd->forwardmove;
    if (out_side)    *out_side    = cmd->sidemove;

    float upspeed = cl_upspeed ? cl_upspeed->value : 200.0f;
    float up = 0.0f;
    bool jump_held = (in_up.state & 3) != 0;
    bool jump_hold_cont = (in_up.state & 1) != 0;
    bool smartjump_on = (cl_smartjump && cl_smartjump->integer != 0);
    bool want_jump_btn = false;
    float jump_up_delta = 0.0f;
    IN_Q1_ComputeJumpSwim(jump_hold_cont, q1_cl.inwater, smartjump_on, upspeed,
                          &want_jump_btn, &jump_up_delta);
    up += jump_up_delta;
    if ((in_down.state & 1) || in_crouch_toggled) up -= upspeed;
    if (out_up) *out_up = up;

    int btns = 0;
    if ((in_attack.state & 3) || (cmd->buttons & BUTTON_ATTACK)) btns |= Q1_BUTTON_ATTACK;
    {
        bool jump_req = jump_held && !(smartjump_on && q1_cl.inwater);
        bool autohop_on = (cl_autohop && cl_autohop->integer != 0);
        bool policy_ok = (q1_cl.maxclients <= 1 || q1_cl.gametype != Q1_GAME_DEATHMATCH);
        bool emit = IN_AutoHop_ShouldEmitJump(autohop_on, jump_req, policy_ok,
                                              q1_cl.onground, q1_cl.inwater,
                                              cl_autohop_prev_jump_q1);
        cl_autohop_prev_jump_q1 = emit;
        if (emit) {
            btns |= Q1_BUTTON_JUMP;
        }
    }
    if ((in_use.state & 3)    || (cmd->buttons & BUTTON_USE))    btns |= Q1_BUTTON_USE;
    if (out_buttons) *out_buttons = btns;

    int imp = Q1_ImpulseQueue_Pop(&q1_impulse_queue);
    if (!imp && in_impulse) {
        imp = in_impulse & 0xff;
    }
    in_impulse = 0;
    if (out_impulse) *out_impulse = imp;
}

void CL_Q1_SetViewAngles(const vec3_t angles)
{
    if (!angles) return;
    VectorCopy(angles, cl.viewangles);
    IN_ViewFilter_Synchronize(&input.view_filter, (in_view_angles_t){
        .pitch = cl.viewangles[PITCH],
        .yaw = cl.viewangles[YAW],
    });
}

static inline bool ready_to_send(void)
{
    unsigned msec;

    if (cl.sendPacketNow) {
        return true;
    }
    if (cls.netchan.message.cursize || cls.netchan.reliable_ack_pending) {
        return true;
    }
    if (!cl_maxpackets->integer) {
        return true;
    }

    if (cl_maxpackets->integer < 10) {
        Cvar_Set("cl_maxpackets", "10");
    }

    msec = 1000 / cl_maxpackets->integer;
    if (msec) {
        msec = 100 / (100 / msec);
    }
    if (cls.realtime - cl.lastTransmitTime < msec) {
        return false;
    }

    return true;
}

static inline bool ready_to_send_hacked(void)
{
    if (!cl_fuzzhack->integer) {
        return true; // packet drop hack disabled
    }

    if (cl.cmdNumber - cl.lastTransmitCmdNumberReal > 2) {
        return true; // can't drop more than 2 cmds
    }

    return ready_to_send();
}

static void compute_buttons_upmove(int *buttons, short *upmove)
{
    int prev_buttons = *buttons;
    *buttons = prev_buttons & ~(BUTTON_CROUCH | BUTTON_JUMP);
    *upmove = 0;
    if (prev_buttons & BUTTON_JUMP)
        *upmove += 200; /* cl_upspeed */
    if (prev_buttons & BUTTON_CROUCH)
        *upmove -= 200; /* cl_upspeed */
}

static void build_delta_move(q2proto_clc_move_delta_t* delta_move, const usercmd_t *from, const usercmd_t *cmd, uint8_t lightlevel)
{
    Q_assert(cmd);

    if (!from) {
        from = &nullUserCmd;
    }

    bool needs_upmove = cls.q2proto_ctx.features.has_upmove;

    int from_buttons = from->buttons;
    short from_upmove = 0;
    int new_buttons = cmd->buttons;
    short new_upmove = 0;
    if (needs_upmove) {
        if (!Com_GameIsKingpin()) {
            from_buttons &= ~BUTTON_HOLSTER;
            new_buttons &= ~BUTTON_HOLSTER;
        }
        compute_buttons_upmove(&from_buttons, &from_upmove);
        compute_buttons_upmove(&new_buttons, &new_upmove);
    }

//
// send the movement message
//
    if (cmd->angles[0] != from->angles[0]) {
        q2proto_var_angles_set_float_comp(&delta_move->angles, 0, cmd->angles[0]);
        delta_move->delta_bits |= Q2P_CMD_ANGLE0;
    }
    if (cmd->angles[1] != from->angles[1]) {
        q2proto_var_angles_set_float_comp(&delta_move->angles, 1, cmd->angles[1]);
        delta_move->delta_bits |= Q2P_CMD_ANGLE1;
    }
    if (cmd->angles[2] != from->angles[2]) {
        q2proto_var_angles_set_float_comp(&delta_move->angles, 2, cmd->angles[2]);
        delta_move->delta_bits |= Q2P_CMD_ANGLE2;
    }
    if (cmd->forwardmove != from->forwardmove) {
        q2proto_var_coords_set_float_comp(&delta_move->move, 0, cmd->forwardmove);
        delta_move->delta_bits |= Q2P_CMD_MOVE_FORWARD;
    }
    if (cmd->sidemove != from->sidemove) {
        q2proto_var_coords_set_float_comp(&delta_move->move, 1, cmd->sidemove);
        delta_move->delta_bits |= Q2P_CMD_MOVE_SIDE;
    }
    // The next one can only happen when is_rerelease == false
    if (new_upmove != from_upmove) {
        q2proto_var_coords_set_float_comp(&delta_move->move, 2, new_upmove);
        delta_move->delta_bits |= Q2P_CMD_MOVE_UP;
    }
    if (new_buttons != from_buttons) {
        delta_move->buttons = new_buttons;
        delta_move->delta_bits |= Q2P_CMD_BUTTONS;
    }

    delta_move->msec = cmd->msec;
    delta_move->lightlevel = lightlevel;
}

/*
=================
CL_SendDefaultCmd
=================
*/
static void CL_SendDefaultCmd(void)
{
    int cursize q_unused;
    usercmd_t *cmd, *oldcmd;
    client_history_t *history;

    // archive this packet
    history = &cl.history[cls.netchan.outgoing_sequence & CMD_MASK];
    history->cmdNumber = cl.cmdNumber;
    history->sent = cls.realtime;    // for ping calculation
    history->rcvd = 0;

    cl.lastTransmitCmdNumber = cl.cmdNumber;

    // see if we are ready to send this packet
    if (!ready_to_send_hacked()) {
        cls.netchan.outgoing_sequence++; // just drop the packet
        return;
    }

    cl.lastTransmitTime = cls.realtime;
    cl.lastTransmitCmdNumberReal = cl.cmdNumber;

    // begin a client move command
    q2proto_clc_message_t move_message = {.type = Q2P_CLC_MOVE};

    // let the server know what the last frame we
    // got was, so the next message can be delta compressed
    if (cl_nodelta->integer || !cl.frame.valid /*|| cls.demowaiting*/) {
        move_message.move.lastframe = -1;   // no compression
    } else {
        move_message.move.lastframe = cl.frame.number;
    }

    // send this and the previous cmds in the message, so
    // if the last packet was dropped, it can be recovered
    cmd = &cl.cmds[(cl.cmdNumber - 2) & CMD_MASK];
    build_delta_move(&move_message.move.moves[0], NULL, cmd, cl.lightlevel);
    oldcmd = cmd;

    cmd = &cl.cmds[(cl.cmdNumber - 1) & CMD_MASK];
    build_delta_move(&move_message.move.moves[1], oldcmd, cmd, cl.lightlevel);
    oldcmd = cmd;

    cmd = &cl.cmds[cl.cmdNumber & CMD_MASK];
    build_delta_move(&move_message.move.moves[2], oldcmd, cmd, cl.lightlevel);

    move_message.move.sequence = cls.netchan.outgoing_sequence;

    q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &move_message);

    P_FRAMES++;

    //
    // deliver the message
    //
    cursize = Netchan_Transmit(&cls.netchan, msg_write.cursize, msg_write.data, 1);
#if USE_DEBUG
    if (cl_showpackets->integer) {
        Com_Printf("%i ", cursize);
    }
#endif

    SZ_Clear(&msg_write);
}

/*
=================
CL_SendBatchedCmd
=================
*/
static void CL_SendBatchedCmd(void)
{
    int i, j, seq, numCmds, numDups;
    q_unused int totalCmds, totalMsec, cursize, bits;
    usercmd_t *cmd, *oldcmd;
    client_history_t *history, *oldest;

    // see if we are ready to send this packet
    if (!ready_to_send()) {
        return;
    }

    // archive this packet
    seq = cls.netchan.outgoing_sequence;
    history = &cl.history[seq & CMD_MASK];
    history->cmdNumber = cl.cmdNumber;
    history->sent = cls.realtime;    // for ping calculation
    history->rcvd = 0;

    cl.lastTransmitTime = cls.realtime;
    cl.lastTransmitCmdNumber = cl.cmdNumber;
    cl.lastTransmitCmdNumberReal = cl.cmdNumber;

    q2proto_clc_message_t move_message = {.type = Q2P_CLC_BATCH_MOVE, .batch_move = {0}};
    if (cl_nodelta->integer || !cl.frame.valid /*|| cls.demowaiting*/) {
        move_message.batch_move.lastframe = -1; // no compression
    } else {
        move_message.batch_move.lastframe = cl.frame.number;
    }

    Cvar_ClampInteger(cl_packetdup, 0, MAX_PACKET_FRAMES - 1);
    numDups = cl_packetdup->integer;

    move_message.batch_move.num_dups = numDups;

    // send this and the previous cmds in the message, so
    // if the last packet was dropped, it can be recovered
    oldcmd = NULL;
    totalCmds = 0;
    totalMsec = 0;
    q2proto_clc_batch_move_frame_t *frame = move_message.batch_move.batch_frames;
    for (i = seq - numDups; i <= seq; i++) {
        oldest = &cl.history[(i - 1) & CMD_MASK];
        history = &cl.history[i & CMD_MASK];

        numCmds = history->cmdNumber - oldest->cmdNumber;
        if (numCmds >= MAX_PACKET_USERCMDS) {
            Com_WPrintf("%s: MAX_PACKET_USERCMDS exceeded\n", __func__);
            MSG_BeginWriting();
            break;
        }
        totalCmds += numCmds;
        frame->num_cmds = numCmds;
        // MSG_WriteBits(numCmds, 5);
        q2proto_clc_move_delta_t *move = frame->moves;
        for (j = oldest->cmdNumber + 1; j <= history->cmdNumber; j++) {
            cmd = &cl.cmds[j & CMD_MASK];
            totalMsec += cmd->msec;
            build_delta_move(move, oldcmd, cmd, cl.lightlevel);
            oldcmd = cmd;
            ++move;
        }
        ++frame;
    }

    q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &move_message);

    P_FRAMES++;

    //
    // deliver the message
    //
    cursize = Netchan_Transmit(&cls.netchan, msg_write.cursize, msg_write.data, 1);
#if USE_DEBUG
    if (cl_showpackets->integer == 1) {
        Com_Printf("%i(%i) ", cursize, totalCmds);
    } else if (cl_showpackets->integer == 2) {
        Com_Printf("%i(%i) ", cursize, totalMsec);
    } else if (cl_showpackets->integer == 3) {
        Com_Printf(" | ");
    }
#endif

    SZ_Clear(&msg_write);
}

static void CL_SendKeepAlive(void)
{
    client_history_t *history;
    int cursize q_unused;

    // archive this packet
    history = &cl.history[cls.netchan.outgoing_sequence & CMD_MASK];
    history->cmdNumber = cl.cmdNumber;
    history->sent = cls.realtime;    // for ping calculation
    history->rcvd = 0;

    cl.lastTransmitTime = cls.realtime;
    cl.lastTransmitCmdNumber = cl.cmdNumber;
    cl.lastTransmitCmdNumberReal = cl.cmdNumber;

    cursize = Netchan_Transmit(&cls.netchan, 0, NULL, 1);
#if USE_DEBUG
    if (cl_showpackets->integer) {
        Com_Printf("%i ", cursize);
    }
#endif
}

static void CL_SendUserinfo(void)
{
    char userinfo[MAX_INFO_STRING];
    cvar_t *var;
    int i;

    if (cls.userinfo_modified == MAX_PACKET_USERINFOS) {
        size_t len = Cvar_BitInfo(userinfo, CVAR_USERINFO);
        Com_DDPrintf("%s: %u: full update\n", __func__, com_framenum);
        q2proto_clc_message_t message = {.type = Q2P_CLC_USERINFO};
        message.userinfo.str.str = userinfo;
        message.userinfo.str.len = len;
        q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);
        MSG_FlushTo(&cls.netchan.message);
    } else if (cls.q2proto_ctx.features.userinfo_delta) {
        Com_DDPrintf("%s: %u: %d updates\n", __func__, com_framenum,
                     cls.userinfo_modified);
        q2proto_clc_message_t message = {.type = Q2P_CLC_USERINFO_DELTA};
        for (i = 0; i < cls.userinfo_modified; i++) {
            var = cls.userinfo_updates[i];
            message.userinfo_delta.name = q2proto_make_string(var->name);
            if (var->flags & CVAR_USERINFO) {
                message.userinfo_delta.value = q2proto_make_string(var->string);
            } else {
                // no longer in userinfo
                message.userinfo_delta.value.len = 0;
            }
            q2proto_client_write(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_WRITE, &message);
        }
        MSG_FlushTo(&cls.netchan.message);
    } else {
        Com_WPrintf("%s: update count is %d, should never happen.\n",
                    __func__, cls.userinfo_modified);
    }
}

static void CL_SendReliable(void)
{
    if (Netchan_SeqTooBig(&cls.netchan)) {
        Com_Error(ERR_DROP, "Outgoing sequence too big");
    }

    if (cls.userinfo_modified) {
        CL_SendUserinfo();
        cls.userinfo_modified = 0;
    }

    if (cls.netchan.message.overflowed) {
        SZ_Clear(&cls.netchan.message);
        Com_Error(ERR_DROP, "Reliable message overflowed");
    }
}

void CL_SendCmd(void)
{
    if (Com_GameUsesQ1Runtime() || Com_GameIsUfoAI()) {
        return;
    }

    if (cls.state < ca_connected) {
        return; // not talking to a server
    }

    // generate usercmds while playing a demo, but do not send them
    if (cls.demo.playback) {
        return;
    }

    if (cls.state != ca_active || sv_paused->integer) {
        // send a userinfo update if needed
        CL_SendReliable();

        // just keepalive or update reliable
        if (Netchan_ShouldUpdate(&cls.netchan)) {
            CL_SendKeepAlive();
        }

        cl.sendPacketNow = false;
        return;
    }

    // are there any new usercmds to send after all?
    if (cl.lastTransmitCmdNumber == cl.cmdNumber) {
        return; // nothing to send
    }

    // send a userinfo update if needed
    CL_SendReliable();

    if (cls.q2proto_ctx.features.batch_move && cl_batchcmds->integer) {
        CL_SendBatchedCmd();
    } else {
        CL_SendDefaultCmd();
    }
    
    CL_Carousel_ClearInput();
    CL_Wheel_ClearInput();

    cl.sendPacketNow = false;
}
