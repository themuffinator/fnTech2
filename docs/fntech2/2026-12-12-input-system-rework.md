# 2026-12-12 — Input System Rework (fnTech3 Alignment & SDL3 Gamepad Framework)

## Scope

Reworked fnTech2's client input, key, command-buffer, platform-backend, UI
navigation, and controller subsystems to align with
[fnTech3](https://github.com/themuffinator/fnTech3)'s proven GPL-2.0-or-later
input architecture while preserving full classic Quake II, Quake II Demo/Test,
Quake II Rerelease, and Blendo Games profile compatibility.

## Observed changes and implemented architecture

1. **Shared pure input policy & math module (`inc/client/input_policy.h`, `src/client/input_policy.c`)**
   - Centralizes pointer ownership (`IN_ResolvePointerOwner`) and presentation
     (`IN_ResolvePointerMode`), decoupling relative gameplay motion, window
     confinement, absolute menu reporting, cursor visibility, and recentering
     instead of conflating them in a single fullscreen grab boolean.
   - Adds overflow-safe 64-bit integer and subpixel float pointer projection
     (`IN_ProjectPointerToDrawable`, `IN_ProjectFloatPointerToDrawable`),
     finite/saturating numeric helpers, checked locale-independent argument
     parsers, wrap-safe bounded elapsed millisecond math, generation-tag
     parsing (`fnt2-gen:<N>`), physical modifier-pair aggregation, multi-style
     mouse acceleration (`0` = classic Q2, `1` = rate power curve, `2` = CPI /
     Quake Live signed power curve + `m_cpi` + `cl_mouseSensCap`), multi-sample
     moving-average view-angle filtering (`in_view_angle_filter_t`), radial
     stick/trigger shaping, and strict UTF-8/UTF-16 decoding.
2. **Command buffer & key hardening (`inc/common/cmd.h`, `src/common/cmd.c`, `inc/client/keys.h`, `src/client/keys.c`)**
   - Reserves `CMD_INPUT_RESERVE` (2048 bytes) on `cmd_buffer` via
     `Cbuf_AddInputText` (with automatic newline separation so appended `+`/`-`
     commands can never concatenate onto non-newline-terminated commands) and
     `Cbuf_InsertInputText`.
   - Expands `K_MAX_KEYS` to `512` (keeping `0..255` unchanged), adding
     `K_MOUSE9`, `K_AUX1..K_AUX16`, `K_JOY1..K_JOY32`, `K_PAD0_*`, `PAD0_A/B/X/Y`
     aliases, and all retail Quake II Rerelease `default.cfg` controller aliases
     (`A_BUTTON`..`Y_BUTTON`, `LEFT_TRIGGER`/`RIGHT_TRIGGER`,
     `LEFT_SHOULDER`/`RIGHT_SHOULDER`, `LEFT_STICK`/`RIGHT_STICK`,
     `DPAD_UP/DOWN/LEFT/RIGHT`).
   - Fixes `anykeydown` duplicate-release drift, aggregates left/right physical
     modifiers in `Key_Event2`, adds `Key_SyncModifiers`, implements
     layout-aware `Key_CharEvent`, adds configurable `cl_consoleKeys` and
     `in_keyboardDebug`, advances per-key binding generations on rebind/reset,
     and adds narrow `Key_ClearMouseStates` / `Key_ClearGamepadStates`.
3. **Core client input & diagnostics (`inc/client/input.h`, `src/client/input.c`, `src/client/main.c`, `src/client/wheel.c`)**
   - Validates key-command generation tags and wrap-safe timestamps in
     `KeyDown`/`KeyUp`/`CL_KeyState`, upgrades `in_mlook` to a full `kbutton_t`,
     drains unsampleable relative deltas during pause/disconnect
     (`CL_SuspendUsercmdInputSampling`), adds `in_nograb`, read-only
     `in_mouseMode`, `inputstatus`, command-line-gated `in_synthetic` +
     `in_synthesize`, and direct analog stick weapon-wheel steering
     (`CL_Wheel_GamepadInput`).
4. **Cross-backend SDL3 gamepad & menu integration (`inc/client/gamepad.h`, `src/client/gamepad.c`, `src/client/ui/menu.c`, `src/client/ui/q2pro.menu`)**
   - Lazy SDL3 `SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD` lifecycle working under
     all video drivers (`win32wgl`, `win32egl`, `sdl`, `x11`, `wayland`),
     paired hotplug event coalescing, `in_availableGamepads`, radial deadzones,
     response curve, look speed, pitch inversion, trigger hysteresis, optional
     rumble (`joy_rumble`, `joy_rumble_test`), menu navigation (`K_PAD0_*`),
     and expanded **Input Setup** and **Gamepad Setup** menus in `q2pro.menu`.
5. **Platform backend alignment (`inc/client/video.h`, `src/windows/client.{h,c}`, `wgl.c`, `egl.c`, `src/unix/video/{sdl,x11,wayland}.c`)**
   - **Win32**: toggles `RIDEV_NOLEGACY | RIDEV_DEVNOTIFY` strictly in
     relative gameplay mode, handles `MOUSE_MOVE_ABSOLUTE`, `WHEEL_DELTA`
     remainder accumulation, `WM_INPUT_DEVICE_CHANGE` (`GIDC_REMOVAL`),
     `WM_CAPTURECHANGED`/`WM_CANCELMODE`, `WM_KILLFOCUS`, AltGr Left-Ctrl
     suppression (`Win_SkipAltGrLeftControl`), `WM_CHAR`/`WM_UNICHAR` native
     text input, `CF_UNICODETEXT` clipboard write, and overflow-safe pointer
     projection.
   - **SDL3**: separates `SDL_WINDOW_INPUT_FOCUS` from mouse hover, handles
     `SDL_EVENT_WINDOW_OCCLUDED`, manages `SDL_StartTextInput` /
     `SDL_StopTextInput` / `SDL_ClearComposition`, delivers UTF-8
     `SDL_EVENT_TEXT_INPUT`, adds temporary `SDL_CaptureMouse` for menu drags,
     fractional wheel accumulation with `SDL_MOUSEWHEEL_FLIPPED`, motion
     gobbling on mode transitions, `SDL_EVENT_MOUSE_REMOVED` /
     `SDL_EVENT_KEYBOARD_REMOVED` recovery, and gamepad event forwarding.
   - **X11 / Wayland**: aligned with `apply_pointer_mode`, `get_mouse_mode`,
     `IN_ProjectPointerToDrawable`, cursor visibility latching, and fractional
     motion preservation.

## Verification evidence

- **Builds & C/C++ unit suites**:
  - `meson/build/win64-dev` (Windows x64, MSVC `19.50.35724`): clean build,
    `11 / 11` Meson tests passing (including new `input_policy_tests`).
  - `meson/build/win32-dev` (Windows x86, MSVC `19.44.35222`, `/WX`): clean
    build, `11 / 11` Meson tests passing (including new `input_policy_tests`).
- **Python contract suite**: `python -m pytest tests/` — `64 / 64` passing
  (including new `tests/input_system_source_tests.py` and existing
  `tests/sdl3_source_tests.py`).
- **Windowed live runtime probes** (`+set vid_fullscreen 0`, isolated
  `.tmp/input-rework/` homedirs, `+set in_synthetic 1`):
  - `q2re` (`win64-dev`, `win32wgl` and `sdl`, retail Steam `rerelease/`):
    both exited `0`, zero `"isn't a valid key"` warnings from retail
    `default.cfg`, verified console (`win32-absolute` / `text_input=1`) ->
    gameplay (`win32-raw-nolegacy` / `rel=1 confine=1 cursor=0`) transition,
    unfocused SDL non-hijack (`sdl3-idle`), narrow `CL_ResetMouseInputState`
    clearing `attack=0` while preserving keyboard `forward=1` (`fwd=400.0`),
    exact CPI/filtered mouse motion (`cl_mouseAccelStyle 2`, `m_cpi 400`,
    `m_filter 3` -> `viewangles=(-0.19, -0.76, 0.00)`), full
    `CL_ResetInputState`, SDL3 gamepad init under both drivers, and engine
    `screenshotpng` captures of **Input Setup** and **Gamepad Setup** menus.
  - `q2` (`win32-dev`, `win32wgl` and `sdl`, retail `E:\Games\q2Clean` with
    `gamex86.dll`): both exited `0`, verified classic `UPARROW`+`MOUSE1`
    narrow reset (`forward=1 fwd=200.0`, `attack=0`), full reset, and menu
    screenshots.

## Open items (not closed by this record)

- Real physical controller hardware testing (Xbox / PlayStation / Switch /
  generic SDL Gamepad hotplug, analog movement/look feel, weapon wheel
  selection, menu navigation, and rumble) on Windows and Linux (`INP-01`
  remains **Partial**).
- Linux x64 runtime verification of X11, Wayland, and SDL3 input paths.
