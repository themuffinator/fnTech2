# INP-02 Implementation & Input Enhancements Verification Record

> **Development status:** Implementation, automated unit/contract testing, and live Windows x64 (`win64-dev`) / Windows x86 (`win32-dev`) runtime verification record for `INP-02` and related input enhancements (13 December 2026). All `INP-02` software subsystems and related KB/M + controller UX enhancements are landed and verified; `INP-02` remains **Partial** until physical DualSense / Switch Pro / Steam Deck / Xbox controller hardware verification across `q2`, `q2re`, and `q1` is recorded.

## 1. Scope implemented

### `INP-02` Core Deliverables
1. **Pure Motion Aiming, Adaptive Sticks, Flick Stick, & Haptic Mixer (`inc/client/gamepad_motion.h`, `src/client/gamepad_motion.c`):**
   - **Gravity-Aligned Player-Space Gyro Fusion:** Complementary filter fusing `SDL_SENSOR_GYRO` (`+ _R/_L` Joy-Con fallback) and `SDL_SENSOR_ACCEL` (`dg/dt = -omega x g` + adaptive 1g-trust blending) to project tilt-independent horizontal player-space yaw (`-dot(omega, up)`) and orthogonalized vertical pitch (`joy_gyro_space` `0` Player Gravity / `1` Controller Local).
   - **Real-World Scale (RWS) & Calibration:** Resolution/FOV-independent RWS scaling (`joy_gyro_sens`, `joy_gyro_pitch_scale`), smooth tremor tightening (`joy_gyro_tightening`), optional fast-flick acceleration (`joy_gyro_accel`), automatic stationary drift calibration (`joy_gyro_autocal`), and one-click manual calibration (`joy_gyro_calibrate`, 1.5 s stillness window with motion-rejection and live stability readout in deg/s).
   - **Flexible Activation & Auto-Suppression (`joy_gyro_mode`):** *Off* (`0`), *Always On* (`1`), *Hold to Enable* (`2`, `+gyro`), *Hold to Disable / Ratchet* (`3`, `+gyro_off`), and *Toggle* (`4`, `joy_gyro_toggle`), plus capacitive DualSense/Steam Deck touchpad touch activation (`joy_gyro_touchpad`) and strict auto-suppression in menus, console, pause, and weapon/item wheels.
   - **Native Flick Stick & Adaptive Stick Ergonomics:** Right-stick Flick Stick (`IN_FlickStick_Update`) with 0-frame engagement latency, configurable ease-out snap duration (`joy_flick_time`), continuous 360° seam-free sweep tracking, and hysteresis disengagement; separate radial inner (`joy_deadzone_left`/`right`), outer (`joy_outer_deadzone`), and optional axial (`joy_axial_deadzone`) deadzones; outer-rim turn-acceleration boost (`joy_outer_boost`, `joy_outer_boost_threshold`, `joy_outer_boost_ramp_ms`); and one-click stick layout presets (`joy_layout` / `joy_preset`: *Modern*, *Southpaw*, *Legacy*, *Flick Stick*).
   - **Gameplay-Driven Dual-Motor & Impulse-Trigger Haptics + Audio-Envelope Fallback + Gyro Dampening:** Zero-allocation 12-voice probabilistic haptic mixer (`IN_Haptic_Step`) driving `SDL_RumbleGamepad()` and `SDL_RumbleGamepadTriggers()` with master scaling (`joy_rumble_scale`), trigger toggle (`joy_trigger_rumble`), automatic **gyro-active rumble dampening** (`joy_rumble_gyro_dampen`, default `0.25`, `0.0` for complete silence while gyro is armed), client combat hooks across `q2`, `q2re`, and `q1` (per-weapon muzzle flashes in `effects.c`, distance-attenuated explosions & hit-confirm in `tent.c` and `q1_cl_main.c`, directional left/right-trigger damage in `parse.c` / `q1_cl_main.c` + classic `q2` health/armor delta detection, and player fall landings in `entities.c`), plus offline 1-pole 220 Hz PCM bass/transient analysis in `sound/mem.c` feeding distance-attenuated audio-envelope fallback haptics in `sound/main.c` for custom mods (automatically suppressed for `90 ms` after explicit combat events so stock weapons never double-rumble).
   - **UI Bug Fix:** Fixed `in_gamepad_rumble` → `joy_rumble` cvar binding mismatch in `src/client/ui_rmlui/rml_runtime.cpp`.

### Related Input Improvements & Enhancements Identified and Implemented
2. **Real Hardware Controller Glyph Auto-Detection (`src/client/gamepad.c`, `src/client/ui_rmlui/rml_runtime.cpp`):**
   - Replaced hardcoded `"xbox"` fallback in `ui_prompt_style auto` with real `SDL_GetRealGamepadType()` + name heuristics (`IN_MapGamepadNameToPromptFamily`) switching prompts automatically across **KB/M**, **PlayStation (Cross/Circle/L1/R1)**, **Nintendo (A/B/L/R)**, **Steam Deck**, and **Xbox (A/B/LB/RB)**.
3. **Modern UI Gamepad Shoulder Tab Cycling (`src/client/ui_rmlui/rml_runtime.cpp`):**
   - Wired `KI_PRIOR` / `KI_NEXT` (`LB`/`RB`, `L1`/`R1`) in Settings `OnKeyEvent()` to cycle Tabs `1..7` cleanly, matching the bottom prompt bar legend.
4. **Modern FPS Toggle Controls, Mouse Y-Invert Sync, Quick-180, & Horizon Reset (`src/client/input.c`):**
   - Added `cl_crouch_toggle` (`togglecrouch`), `cl_sprint_toggle` (`togglesprint`) with automatic reset on `CL_ClearKeyCommandInputState()` so toggles never stick on death/menu/disconnect; bidirectional `m_invert_y` ↔ `m_pitch` sign sync preserving legacy negative-`m_pitch` configs; smooth `turn180` (`joy_turn180_time`) usable from keyboard or controller; and smooth `joy_gyro_reset_horizon`.
5. **DualSense / DS4 Adaptive RGB Lightbar (`joy_led`) & Controller Battery / Live Telemetry UI:**
   - Added throttled `SDL_SetGamepadLED()` health/damage/underwater/menu color feedback and `SDL_GetGamepadPowerInfo()` battery reporting.
   - Added dynamic `MTYPE_GAMEPAD_DEVICE` (`gamepaddevice`) controller picker and dedicated `Gyro & Haptics` menu in Classic `q2pro.menu`, plus live **Controller & Gyro Telemetry / Calibration** card, live `in_gamepadIndex` picker, and full Mouse + Gamepad + Gyro + Haptics rows in Modern Settings Tab 4 while preserving `0.00` layout passes at rest.
6. **Extended `in_synthesize` Diagnostic Harness:**
   - Extended `+set in_synthetic 1` (`in_synthesize gamepad`, `gyro`, `haptic`) for deterministic automated live-client verification without requiring physical hardware or OS input grabbing.

## 2. Verification evidence

### Automated builds & unit tests
- **Windows x64 (`meson/build/win64-dev`, MSVC 19.50 x64):** Clean compile (0 warnings, 0 errors); `meson test` **19 / 19 passed** (including new `gamepad_motion_tests`, `input_policy_tests`, `audio_hotplug_tests`, and updated `rmlui_core_tests` verifying shoulder tab cycling, PlayStation auto-glyphs, and `0` resting layouts on Tab 4 Controls).
- **Windows x86 (`meson/build/win32-dev`, MSVC 19.44 x86):** Clean compile of all `INP-02` targets and `meson test` **19 / 19 passed** (including `gamepad_motion_tests` and `rmlui_core_tests`).
- **Python contract suite:** `tests/input_system_source_tests.py` (8/8 passed, including new `test_inp02_gyro_flickstick_haptics_and_ui_contracts`), `tests/openal_source_tests.py` (5/5), `tests/sdl3_source_tests.py` (6/6), plus roadmap/docs/online checks — **all passed**.

### Live Windows windowed runtime probes (`vid_fullscreen 0`, isolated `.tmp/inp02/`)
1. **`q2re` (`win64-dev`, `+set in_synthetic 1`, stock `game_x64.dll`):**
   - Exited `0`. Verified `m_invert_y` (`m_pitch` `-0.022` ↔ `0.022`), `cl_crouch_toggle 1; togglecrouch` (`BUTTON_CROUCH = 16` → `0`), `joy_preset flickstick` (`layout=Flick Stick`), 45°-tilted gravity-aligned player-space gyro (`omega=(0, 0.7071, 0.7071)`, `accel=(0, 6.934, 6.934)`, `dt=50 ms`, `RWS=2.0x` → exact `cl.viewangles=(0.00, 5.73, 0.00)` with zero pitch drift), Flick Stick right flick (`5.73 -> -84.27`, exact `-90.00°`), smooth `turn180` (`-84.27 -> -264.27`, exact `-180.00°`), and combat haptics with gyro dampening (`joy_gyro_mode 0`: `lo=0.52 hi=0.30 lt=0.25 rt=0.25` vs `joy_gyro_mode 1`: `lo=0.17 hi=0.11 lt=0.22 rt=0.22`).
   - Vulkan `screenshotpng` verified Modern Settings Tab 4 (**Controls** with live `CONTROLLER & GYRO` telemetry card) and Classic `Gamepad Setup` & `Gyro & Haptics` menus.
2. **`q2` classic (`win32-dev` x86, retail 32-bit `gamex86.dll`, OpenGL, Classic UI):**
   - Exited `0`. Loaded retail `gamex86.dll` on `base1`, verified `m_invert_y`, `cl_crouch_toggle`, `joy_preset southpaw`/`legacy`/`flickstick`, `joy_gyro_calibrate` (`cal=calibrating`), and Classic `Gamepad Setup` / `Gyro & Haptics` menus.

## 3. Remaining qualification before closing `INP-02`
- Verify on physical DualSense / Switch Pro / Steam Deck / Xbox controller hardware (real IMU gravity alignment, drift calibration, Flick Stick feel, outer-rim boost, dual-motor + impulse-trigger combat & audio-envelope haptics with gyro dampening, RGB LED, and Linux SDL3 runtime) across `q2`, `q2re`, and `q1`.
