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
#include "client/input_policy.h"

#if USE_SDL
#include <SDL3/SDL.h>
#endif

static cvar_t *in_gamepad;
static cvar_t *in_gamepadIndex;
static cvar_t *in_availableGamepads;
static cvar_t *joy_deadzone_left;
static cvar_t *joy_deadzone_right;
static cvar_t *joy_trigger_threshold;
static cvar_t *joy_response_curve;
static cvar_t *joy_yawspeed;
static cvar_t *joy_pitchspeed;
static cvar_t *joy_invert_pitch;
static cvar_t *joy_rumble;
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
    { K_PAD0_DPAD_UP,           "invuse" },
    { K_PAD0_DPAD_DOWN,         "help" },
    { K_PAD0_DPAD_LEFT,         "invprev" },
    { K_PAD0_DPAD_RIGHT,        "invnext" },
    { K_PAD0_BACK,              "score" },
    { K_PAD0_START,             "menu_main" },
};

static bool IN_Gamepad_HasAnyPadBinding(void)
{
    for (int key = K_PAD0_FIRST; key <= K_PAD0_LAST; key++) {
        // Key_EnumBindings scans bindings by command; check via Key_IsDown-style loop?
        // Reuse Key_EnumBindings isn't needed if we check defaults: check our default cmds.
        (void)key;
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

    for (size_t i = 0; i < q_countof(pad_default_binds); i++) {
        Key_SetBinding(pad_default_binds[i].key, pad_default_binds[i].binding);
    }

    Com_Printf("Applied default gamepad bindings (PAD0_*).\n");
}

static void IN_Gamepad_BindDefaults_f(void)
{
    IN_Gamepad_ApplyDefaultBinds(true);
}

static void IN_Gamepad_RumbleTest_f(void)
{
    IN_Gamepad_Rumble(0.6f, 0.4f, 250);
}

#if USE_SDL

enum {
    PAD_DIR_UP = 0,
    PAD_DIR_DOWN,
    PAD_DIR_LEFT,
    PAD_DIR_RIGHT,
    PAD_DIR_COUNT
};

typedef struct {
    bool                registered;
    bool                sdl_subsystem_active;
    bool                topology_dirty;
    SDL_Gamepad         *gamepad;
    SDL_Joystick        *joystick;
    SDL_JoystickID      active_id;
    char                active_name[128];
    int                 connected_count;

    bool                button_state[K_PAD0_LAST - K_PAD0_FIRST + 1];
    bool                joy_button_state[K_JOYLAST - K_JOYFIRST + 1];
    bool                trigger_state[2];
    bool                left_dir_state[PAD_DIR_COUNT];
    bool                right_dir_state[PAD_DIR_COUNT];
    unsigned            menu_repeat_next_ms[PAD_DIR_COUNT];

    in_gamepad_sample_t sample;
} gamepad_state_t;

static gamepad_state_t gp;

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

static void IN_Gamepad_CloseActiveDevice(void)
{
    if (gp.gamepad) {
        SDL_CloseGamepad(gp.gamepad);
        gp.gamepad = NULL;
    }
    if (gp.joystick) {
        SDL_CloseJoystick(gp.joystick);
        gp.joystick = NULL;
    }
    gp.active_id = 0;
    gp.active_name[0] = '\0';
}

static void IN_Gamepad_ClearTrackedState(void)
{
    memset(gp.button_state, 0, sizeof(gp.button_state));
    memset(gp.joy_button_state, 0, sizeof(gp.joy_button_state));
    memset(gp.trigger_state, 0, sizeof(gp.trigger_state));
    memset(gp.left_dir_state, 0, sizeof(gp.left_dir_state));
    memset(gp.right_dir_state, 0, sizeof(gp.right_dir_state));
    memset(gp.menu_repeat_next_ms, 0, sizeof(gp.menu_repeat_next_ms));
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

    bool active_still_present = false;
    for (int i = 0; i < gp.connected_count; i++) {
        SDL_JoystickID id = ids[i];
        if (id == gp.active_id && (gp.gamepad || gp.joystick))
            active_still_present = true;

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

    if (gp.connected_count == 0) {
        if (gp.gamepad || gp.joystick) {
            Com_Printf("Gamepad disconnected.\n");
            IN_Gamepad_CloseActiveDevice();
            IN_Gamepad_ResetState();
        }
        SDL_free(ids);
        return;
    }

    int preferred = in_gamepadIndex ? in_gamepadIndex->integer : 0;
    if (preferred < 0 || preferred >= gp.connected_count)
        preferred = 0;

    SDL_JoystickID target_id = ids[preferred];
    if (active_still_present && gp.active_id == target_id) {
        SDL_free(ids);
        return;
    }

    if (gp.gamepad || gp.joystick) {
        IN_Gamepad_CloseActiveDevice();
        IN_Gamepad_ResetState();
    }

    if (SDL_IsGamepad(target_id)) {
        gp.gamepad = SDL_OpenGamepad(target_id);
        if (gp.gamepad) {
            gp.active_id = target_id;
            const char *name = SDL_GetGamepadName(gp.gamepad);
            Q_strlcpy(gp.active_name, (name && name[0]) ? name : "SDL Gamepad", sizeof(gp.active_name));
            Com_Printf("Gamepad opened: %s (id=%u, standard mapping)\n",
                       gp.active_name, (unsigned)target_id);
            if (joy_default_binds && joy_default_binds->integer) {
                IN_Gamepad_ApplyDefaultBinds(false);
            }
        }
    }

    if (!gp.gamepad) {
        gp.joystick = SDL_OpenJoystick(target_id);
        if (gp.joystick) {
            gp.active_id = target_id;
            const char *name = SDL_GetJoystickName(gp.joystick);
            Q_strlcpy(gp.active_name, (name && name[0]) ? name : "SDL Joystick", sizeof(gp.active_name));
            Com_Printf("Joystick opened: %s (id=%u, raw mapping)\n",
                       gp.active_name, (unsigned)target_id);
        }
    }

    SDL_free(ids);
}

static void IN_Gamepad_StartSubsystem(void)
{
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
    IN_Gamepad_CloseActiveDevice();
    IN_Gamepad_ResetState();

    if (gp.sdl_subsystem_active) {
        SDL_QuitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD);
        gp.sdl_subsystem_active = false;
    }

    gp.connected_count = 0;
    gp.topology_dirty = false;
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
    if (gp.sdl_subsystem_active)
        gp.topology_dirty = true;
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
            }
            gp.topology_dirty = true;
        }
        return true;

    case SDL_EVENT_JOYSTICK_AXIS_MOTION:
    case SDL_EVENT_JOYSTICK_BALL_MOTION:
    case SDL_EVENT_JOYSTICK_HAT_MOTION:
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
    case SDL_EVENT_JOYSTICK_BUTTON_UP:
    case SDL_EVENT_JOYSTICK_BATTERY_UPDATED:
    case SDL_EVENT_JOYSTICK_UPDATE_COMPLETE:
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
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
    bool in_menu = allow_menu_repeat && ((Key_GetDest() & KEY_MENU) != 0);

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
            // Re-emit keydown repeat for smooth menu scrolling on analog stick.
            Key_Event((unsigned)dir_keys[i], true, com_eventTime);
            gp.menu_repeat_next_ms[i] = com_eventTime + 120u;
        }
    }
}

static void IN_Gamepad_PollActiveDevice(void)
{
    memset(&gp.sample, 0, sizeof(gp.sample));

    if (!gp.gamepad && !gp.joystick)
        return;

    float dz_left = joy_deadzone_left ? Q_clipf(joy_deadzone_left->value, 0.0f, 0.90f) : 0.15f;
    float dz_right = joy_deadzone_right ? Q_clipf(joy_deadzone_right->value, 0.0f, 0.90f) : 0.15f;
    float trig_thresh = joy_trigger_threshold ? Q_clipf(joy_trigger_threshold->value, 0.05f, 0.95f) : 0.25f;
    float curve = joy_response_curve ? Q_clipf(joy_response_curve->value, 0.5f, 4.0f) : 1.7f;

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

    if (gp.gamepad) {
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++) {
            int key = IN_Gamepad_MapSDLButton((SDL_GamepadButton)b);
            if (key >= 0) {
                bool down = SDL_GetGamepadButton(gp.gamepad, (SDL_GamepadButton)b);
                IN_Gamepad_EmitPadKey(key, down);
            }
        }

        // Triggers with press/release hysteresis
        float lt = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
        float rt = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
        if (lt < 0.0f) lt = 0.0f;
        if (rt < 0.0f) rt = 0.0f;

        bool lt_down = gp.trigger_state[0] ? (lt > trig_thresh * 0.7f) : (lt >= trig_thresh);
        bool rt_down = gp.trigger_state[1] ? (rt > trig_thresh * 0.7f) : (rt >= trig_thresh);
        gp.trigger_state[0] = lt_down;
        gp.trigger_state[1] = rt_down;
        IN_Gamepad_EmitPadKey(K_PAD0_LEFTTRIGGER, lt_down);
        IN_Gamepad_EmitPadKey(K_PAD0_RIGHTTRIGGER, rt_down);

        raw_lx = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_LEFTX));
        raw_ly = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_LEFTY));
        raw_rx = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_RIGHTX));
        raw_ry = IN_NormalizeSignedAxis16(SDL_GetGamepadAxis(gp.gamepad, SDL_GAMEPAD_AXIS_RIGHTY));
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

    in_stick_vec_t left_stick = IN_ShapeRadialStick(raw_lx, raw_ly, dz_left, 1.0f);
    in_stick_vec_t right_linear = IN_ShapeRadialStick(raw_rx, raw_ry, dz_right, 1.0f);
    in_stick_vec_t right_curved = IN_ShapeRadialStick(raw_rx, raw_ry, dz_right, curve);

    IN_Gamepad_UpdateStickDigital(raw_lx, raw_ly, gp.left_dir_state, left_dir_keys, true);
    IN_Gamepad_UpdateStickDigital(raw_rx, raw_ry, gp.right_dir_state, right_dir_keys, false);

    gp.sample.active = true;
    gp.sample.move_forward = -left_stick.y;
    gp.sample.move_side = left_stick.x;
    gp.sample.look_yaw = right_curved.x;
    gp.sample.look_pitch = right_curved.y;
    gp.sample.wheel_x = right_linear.x;
    gp.sample.wheel_y = right_linear.y;
    gp.sample.wheel_active = (right_linear.magnitude > 0.0f);
    gp.sample.invert_pitch = joy_invert_pitch && (joy_invert_pitch->integer != 0);
    gp.sample.yaw_speed = joy_yawspeed ? Q_clipf(joy_yawspeed->value, 10.0f, 1000.0f) : 220.0f;
    gp.sample.pitch_speed = joy_pitchspeed ? Q_clipf(joy_pitchspeed->value, 10.0f, 1000.0f) : 160.0f;
}

void IN_Gamepad_Init(void)
{
    if (!gp.registered) {
        Cmd_AddCommand("joy_bind_defaults", IN_Gamepad_BindDefaults_f);
        Cmd_AddCommand("joy_rumble_test", IN_Gamepad_RumbleTest_f);
        gp.registered = true;
    }

    in_gamepad = Cvar_Get("in_gamepad", "1", CVAR_ARCHIVE);
    in_gamepad->changed = in_gamepad_changed;

    in_gamepadIndex = Cvar_Get("in_gamepadIndex", "0", CVAR_ARCHIVE);
    in_gamepadIndex->changed = in_gamepad_index_changed;

    in_availableGamepads = Cvar_Get("in_availableGamepads", "", CVAR_ROM);

    joy_deadzone_left = Cvar_Get("joy_deadzone_left", "0.15", CVAR_ARCHIVE);
    joy_deadzone_right = Cvar_Get("joy_deadzone_right", "0.15", CVAR_ARCHIVE);
    joy_trigger_threshold = Cvar_Get("joy_trigger_threshold", "0.25", CVAR_ARCHIVE);
    joy_response_curve = Cvar_Get("joy_response_curve", "1.7", CVAR_ARCHIVE);
    joy_yawspeed = Cvar_Get("joy_yawspeed", "220", CVAR_ARCHIVE);
    joy_pitchspeed = Cvar_Get("joy_pitchspeed", "160", CVAR_ARCHIVE);
    joy_invert_pitch = Cvar_Get("joy_invert_pitch", "0", CVAR_ARCHIVE);
    joy_rumble = Cvar_Get("joy_rumble", "1", CVAR_ARCHIVE);
    joy_default_binds = Cvar_Get("joy_default_binds", "1", CVAR_ARCHIVE);

    if (in_gamepad->integer) {
        IN_Gamepad_StartSubsystem();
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
    if (Com_IsHeadless() || !gp.sdl_subsystem_active)
        return;

    // When SDL video is NOT active (e.g. win32wgl, x11, wayland), pump SDL
    // event maintenance here and drain joystick/gamepad events cleanly without
    // touching any native OS window queue.
    if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        SDL_PumpEvents();
        SDL_Event events[32];
        int n = SDL_PeepEvents(events, q_countof(events), SDL_GETEVENT,
                               SDL_EVENT_JOYSTICK_AXIS_MOTION,
                               SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED);
        for (int i = 0; i < n; i++) {
            IN_Gamepad_HandleSDLEvent(&events[i]);
        }
    }

    if (gp.topology_dirty) {
        IN_Gamepad_RefreshDevices();
    }

    if (cls.active != ACT_ACTIVATED) {
        if (gp.sample.active) {
            IN_Gamepad_ResetState();
        }
        return;
    }

    IN_Gamepad_PollActiveDevice();
}

void IN_Gamepad_Sample(in_gamepad_sample_t *out)
{
    if (!out)
        return;
    *out = gp.sample;
}

void IN_Gamepad_Rumble(float low_freq, float high_freq, unsigned duration_ms)
{
    if (Com_IsHeadless() || !gp.sdl_subsystem_active || !joy_rumble || !joy_rumble->integer)
        return;

    if (cls.active != ACT_ACTIVATED)
        return;

    low_freq = Q_clipf(IN_FiniteOr(low_freq, 0.0f), 0.0f, 1.0f);
    high_freq = Q_clipf(IN_FiniteOr(high_freq, 0.0f), 0.0f, 1.0f);
    if (duration_ms > 2000u)
        duration_ms = 2000u;

    Uint16 low_u16 = (Uint16)(low_freq * 65535.0f + 0.5f);
    Uint16 high_u16 = (Uint16)(high_freq * 65535.0f + 0.5f);

    if (gp.gamepad) {
        SDL_RumbleGamepad(gp.gamepad, low_u16, high_u16, (Uint32)duration_ms);
    } else if (gp.joystick) {
        SDL_RumbleJoystick(gp.joystick, low_u16, high_u16, (Uint32)duration_ms);
    }
}

void IN_Gamepad_PrintStatus(void)
{
    Com_Printf("  gamepad enabled=%d sdl_active=%d connected=%d active=%s (%s)\n",
               in_gamepad ? in_gamepad->integer : 0,
               gp.sdl_subsystem_active ? 1 : 0,
               gp.connected_count,
               gp.active_name[0] ? gp.active_name : "none",
               gp.gamepad ? "standard" : (gp.joystick ? "raw" : "none"));
    if (gp.sample.active) {
        Com_Printf("  gamepad axes move=(%.2f, %.2f) look=(%.2f, %.2f) dz=(%.2f, %.2f) curve=%.2f\n",
                   gp.sample.move_forward, gp.sample.move_side,
                   gp.sample.look_yaw, gp.sample.look_pitch,
                   joy_deadzone_left ? joy_deadzone_left->value : 0.15f,
                   joy_deadzone_right ? joy_deadzone_right->value : 0.15f,
                   joy_response_curve ? joy_response_curve->value : 1.7f);
    }
}

#else // !USE_SDL

void IN_Gamepad_Init(void)
{
    in_gamepad = Cvar_Get("in_gamepad", "0", CVAR_ARCHIVE);
    in_gamepadIndex = Cvar_Get("in_gamepadIndex", "0", CVAR_ARCHIVE);
    in_availableGamepads = Cvar_Get("in_availableGamepads", "", CVAR_ROM);
    joy_deadzone_left = Cvar_Get("joy_deadzone_left", "0.15", CVAR_ARCHIVE);
    joy_deadzone_right = Cvar_Get("joy_deadzone_right", "0.15", CVAR_ARCHIVE);
    joy_trigger_threshold = Cvar_Get("joy_trigger_threshold", "0.25", CVAR_ARCHIVE);
    joy_response_curve = Cvar_Get("joy_response_curve", "1.7", CVAR_ARCHIVE);
    joy_yawspeed = Cvar_Get("joy_yawspeed", "220", CVAR_ARCHIVE);
    joy_pitchspeed = Cvar_Get("joy_pitchspeed", "160", CVAR_ARCHIVE);
    joy_invert_pitch = Cvar_Get("joy_invert_pitch", "0", CVAR_ARCHIVE);
    joy_rumble = Cvar_Get("joy_rumble", "1", CVAR_ARCHIVE);
    joy_default_binds = Cvar_Get("joy_default_binds", "1", CVAR_ARCHIVE);
    Cmd_AddCommand("joy_bind_defaults", IN_Gamepad_BindDefaults_f);
    Cmd_AddCommand("joy_rumble_test", IN_Gamepad_RumbleTest_f);
}

void IN_Gamepad_Shutdown(void) {}
void IN_Gamepad_Frame(void) {}
void IN_Gamepad_ResetState(void) { Key_ClearGamepadStates(); }

void IN_Gamepad_Sample(in_gamepad_sample_t *out)
{
    if (out)
        memset(out, 0, sizeof(*out));
}

void IN_Gamepad_Rumble(float low_freq, float high_freq, unsigned duration_ms)
{
    (void)low_freq;
    (void)high_freq;
    (void)duration_ms;
}

void IN_Gamepad_PrintStatus(void)
{
    Com_Printf("  gamepad unavailable (built without SDL3)\n");
}

#endif // USE_SDL
