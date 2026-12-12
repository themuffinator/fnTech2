from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def _read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def test_command_buffer_reserves_input_headroom() -> None:
    cmd_h = _read("inc/common/cmd.h")
    cmd_c = _read("src/common/cmd.c")
    keys_c = _read("src/client/keys.c")

    assert "CMD_INPUT_RESERVE" in cmd_h
    assert "bool Cbuf_AddInputText(" in cmd_h
    assert "Cbuf_NormalLimit(" in cmd_c
    assert "Cbuf_AddInputText(&cmd_buffer," in keys_c


def test_key_subsystem_hardening_and_expanded_keycodes() -> None:
    keys_h = _read("inc/client/keys.h")
    keys_c = _read("src/client/keys.c")

    assert "#define K_MAX_KEYS" in keys_h
    assert "#define K_PAD0_SOUTH" in keys_h
    assert "#define K_JOY1" in keys_h
    assert "#define K_AUX1" in keys_h
    assert "Key_ClearMouseStates(" in keys_h
    assert "Key_ClearGamepadStates(" in keys_h
    assert "Key_SyncModifiers(" in keys_h
    assert "Key_GetBindingGeneration(" in keys_h

    assert "IN_ModifierPair_Update(" in keys_c
    assert "IN_COMMAND_GEN_PREFIX" in keys_c
    assert "cl_consoleKeys" in keys_c
    assert "in_keyboardDebug" in keys_c
    assert "void Key_CharEvent(int key)" in keys_c
    assert "vid && vid->native_text_input" in keys_c
    # Retail Quake II Rerelease default.cfg controller aliases
    for alias in (
        '"A_BUTTON"', '"B_BUTTON"', '"X_BUTTON"', '"Y_BUTTON"',
        '"LEFT_TRIGGER"', '"RIGHT_TRIGGER"',
        '"LEFT_SHOULDER"', '"RIGHT_SHOULDER"',
        '"LEFT_STICK"', '"RIGHT_STICK"',
        '"DPAD_UP"', '"DPAD_DOWN"', '"DPAD_LEFT"', '"DPAD_RIGHT"',
    ):
        assert alias in keys_c


def test_client_input_uses_shared_policy_and_diagnostics() -> None:
    input_c = _read("src/client/input.c")

    assert "IN_ResolvePointerOwner(" in input_c
    assert "IN_ResolvePointerMode(" in input_c
    assert "IN_TransformMouseMotion(" in input_c
    assert "IN_ViewFilter_Begin(" in input_c
    assert "IN_ViewFilter_End(" in input_c
    assert "IN_ParseGenerationTag(" in input_c
    assert "IN_BoundedElapsedMs(" in input_c
    assert "CL_SuspendUsercmdInputSampling(" in input_c
    assert "CL_ResetMouseInputState(" in input_c
    assert "CL_ResetInputState(" in input_c
    assert '"inputstatus"' in input_c
    assert '"in_synthesize"' in input_c
    assert '"in_synthetic"' in input_c
    assert '"cl_mouseAccelStyle"' in input_c
    assert '"m_cpi"' in input_c
    assert '"in_nograb"' in input_c


def test_all_video_backends_adopt_shared_pointer_policy() -> None:
    win_c = _read("src/windows/client.c")
    sdl_c = _read("src/unix/video/sdl.c")
    x11_c = _read("src/unix/video/x11.c")
    wl_c = _read("src/unix/video/wayland.c")

    # Win32 backend contracts
    assert "Win_ApplyPointerMode(" in win_c
    assert "Win_SkipAltGrLeftControl(" in win_c
    assert "RIDEV_NOLEGACY" in win_c
    assert "WM_INPUT_DEVICE_CHANGE" in win_c
    assert "WM_CHAR:" in win_c
    assert "WM_UNICHAR:" in win_c
    assert "IN_ProjectPointerToDrawable(" in win_c
    assert "MOUSE_MOVE_ABSOLUTE" in win_c
    assert "FIXME: handle WHEEL_DELTA" not in win_c

    # SDL3 backend contracts
    assert "apply_pointer_mode(" in sdl_c
    assert "SDL_StartTextInput(" in sdl_c
    assert "SDL_StopTextInput(" in sdl_c
    assert "SDL_ClearComposition(" in sdl_c
    assert "SDL_EVENT_TEXT_INPUT:" in sdl_c
    assert "SDL_EVENT_MOUSE_REMOVED:" in sdl_c
    assert "SDL_EVENT_KEYBOARD_REMOVED:" in sdl_c
    assert "SDL_CaptureMouse(" in sdl_c
    assert "IN_ProjectFloatPointerToDrawable(" in sdl_c
    assert "IN_Gamepad_HandleSDLEvent(" in sdl_c

    # X11 & Wayland backend contracts
    assert "apply_pointer_mode(" in x11_c
    assert "IN_ProjectPointerToDrawable(" in x11_c
    assert "apply_pointer_mode(" in wl_c
    assert "IN_ProjectPointerToDrawable(" in wl_c


def test_gamepad_subsystem_and_menu_integration() -> None:
    gamepad_c = _read("src/client/gamepad.c")
    menu_c = _read("src/client/ui/menu.c")
    q2pro_menu = _read("src/client/ui/q2pro.menu")
    wheel_c = _read("src/client/wheel.c")

    assert "SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD" in gamepad_c
    assert "SDL_QuitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD)" in gamepad_c
    assert "SDL_OpenGamepad(" in gamepad_c
    assert "IN_ShapeRadialStick(" in gamepad_c
    assert "SDL_RumbleGamepad(" in gamepad_c
    assert "Key_ClearGamepadStates()" in gamepad_c

    assert "K_PAD0_SOUTH" in menu_c
    assert "K_PAD0_EAST" in menu_c
    assert "K_PAD0_DPAD_UP" in menu_c
    assert "K_PAD0_LEFTSTICK_UP" in menu_c

    assert "begin gamepad" in q2pro_menu
    assert "cl_mouseAccelStyle" in q2pro_menu
    assert "m_cpi" in q2pro_menu
    assert "joy_deadzone_left" in q2pro_menu
    assert "joy_response_curve" in q2pro_menu
    assert "joy_rumble" in q2pro_menu

    assert "void CL_Wheel_GamepadInput(" in wheel_c


def test_mouse_is_not_clamped_and_handles_window_enter_leave_transitions() -> None:
    ui_c = _read("src/client/ui/ui.c")
    ui_h = _read("inc/client/ui.h")
    input_c = _read("src/client/input.c")
    policy_c = _read("src/client/input_policy.c")
    win_c = _read("src/windows/client.c")
    sdl_c = _read("src/unix/video/sdl.c")
    x11_c = _read("src/unix/video/x11.c")
    wl_c = _read("src/unix/video/wayland.c")

    # UI must not clamp mouse coordinates to window bounds or warp OS cursor on menu open
    assert "x = Q_clip(x, 0, r_config.width - 1);" not in ui_c
    assert "y = Q_clip(y, 0, r_config.height - 1);" not in ui_c
    assert "IN_WarpMouse(" not in ui_c
    assert "void UI_MouseEnter(void)" in ui_c
    assert "void UI_MouseLeave(void)" in ui_c
    assert "UI_MouseEnter(void);" in ui_h
    assert "UI_MouseLeave(void);" in ui_h
    assert "uis.mouseInWindow = IN_PointerInBounds(" in ui_c

    # Shared pointer policy and client input track in-window vs out-of-window cleanly
    assert "bool IN_PointerInBounds(" in policy_c
    assert "bool IN_FloatPointerInBounds(" in policy_c
    assert "IN_NotifyPointerWindowState(" in input_c

    # All four backends handle enter/leave transitions cleanly
    assert "TME_LEAVE" in win_c
    assert "WM_MOUSELEAVE:" in win_c
    assert "WM_SETCURSOR:" in win_c
    assert "UI_MouseLeave();" in win_c
    assert "SDL_EVENT_WINDOW_MOUSE_ENTER:" in sdl_c
    assert "SDL_EVENT_WINDOW_MOUSE_LEAVE:" in sdl_c
    assert "sdl.outside_capture" in sdl_c
    assert "UI_MouseLeave();" in sdl_c
    assert "EnterWindowMask | LeaveWindowMask" in x11_c
    assert "case EnterNotify:" in x11_c
    assert "case LeaveNotify:" in x11_c
    assert "UI_MouseLeave();" in x11_c
    assert "IN_NotifyPointerWindowState(true);" in wl_c
    assert "UI_MouseLeave();" in wl_c


def test_headless_runs_never_grab_input() -> None:
    common_c = _read("src/common/common.c")
    common_h = _read("inc/common/common.h")
    sys_win_c = _read("src/windows/system.c")
    sys_unix_c = _read("src/unix/system.c")
    input_c = _read("src/client/input.c")
    gamepad_c = _read("src/client/gamepad.c")
    win_c = _read("src/windows/client.c")
    sdl_c = _read("src/unix/video/sdl.c")
    x11_c = _read("src/unix/video/x11.c")
    wl_c = _read("src/unix/video/wayland.c")

    assert "bool Com_IsHeadless(void);" in common_h
    assert 'Cvar_Get("com_headless"' in common_c
    assert "FNTECH2_HEADLESS" in common_c
    assert "SDL_VIDEO_DRIVER" in common_c
    assert "Sys_IsHeadlessSession()" in common_c
    assert "bool Sys_IsHeadlessSession(void)" in sys_win_c
    assert "WSF_VISIBLE" in sys_win_c
    assert "bool Sys_IsHeadlessSession(void)" in sys_unix_c

    assert "if (Com_IsHeadless())" in input_c
    assert "if (Com_IsHeadless())" in gamepad_c
    assert "bool Win_IsHeadless(void)" in win_c
    assert "if (Com_IsHeadless())" in win_c
    assert "SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN" in sdl_c
    assert "if (sdl.headless || Com_IsHeadless())" in sdl_c
    assert "if (Com_IsHeadless())" in x11_c
    assert "if (Com_IsHeadless())" in wl_c
