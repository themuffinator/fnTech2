# INP-03: High-Rate Mouse Coalescing, Late Look, Multi-Pad Handover, RmlUi OSK & Controller Test Panel

> **Date:** 15 December 2026  
> **Gate:** `INP-03` ([Audio, input, UI, and launcher roadmap](roadmap/ux-audio-input.md))  
> **Baseline commit:** `667369b0` (`0.1.0` development)  
> **Scope:** Clean-room implementation and cross-platform qualification of `1–8 kHz` mouse report coalescing (`inputStats`), strictly opt-in presentation-only late look (`in_lateLook 0|1`), multi-pad auto-handover with virtual-twin remapper guard, single-player disconnect auto-pause, low-battery HUD notice, built-in RmlUi On-Screen Keyboard (`ui_onScreenKeyboard`), and Settings → Controls → Controller Test Panel.

## Summary of Implementation

1. **High-Rate Mouse Report Coalescing (`1–8 kHz`) & `inputStats` (`inc/client/input_policy.h`, `src/client/input_policy.c`, `src/windows/client.c`, `src/unix/video/sdl.c`, `src/client/input.c`):**
   - Added `input_mouse_coalescer_t` (`IN_Policy_MouseCoalesceAdd`, `IN_Policy_MouseCoalesceFlush`, `IN_Policy_MouseCoalesceReset`) to fold consecutive raw Win32 `WM_INPUT` and SDL3 `SDL_EVENT_MOUSE_MOTION` reports into a single per-poll batch while preserving sub-pixel floating-point deltas (`int64` / `double` precision) and clamping anomalous bursts cleanly.
   - Added `inputStats` command reporting live coalesced report rate (`Hz`), reports/poll ratio, peak coalesced batch size, late-look state, active gamepad count, and active controller identity.
2. **Strictly Opt-In Presentation-Only Late Look (`in_lateLook 0|1`, `src/client/input_policy.c`, `src/client/input.c`, `src/client/entities.c`):**
   - Default `0` (`CVAR_ARCHIVE`). When enabled, unconsumed raw mouse yaw/pitch deltas since the last simulation frame are applied solely to the rendered 3D camera (`cl.refdef.viewangles`) and first-person viewmodel via `IN_Policy_LateLookPeek()` and single-consumed into authoritative simulation via `IN_Policy_LateLookConsume()`.
   - Zero alteration to authoritative `usercmd_t`, firing traces, client-side prediction, network packets, or demo recordings.
3. **Multi-Pad Auto-Handover, Virtual-Twin Remapper Guard, Disconnect Auto-Pause & Battery Notice (`inc/client/gamepad.h`, `src/client/gamepad.c`, `src/client/screen.c`):**
   - Opens all connected SDL3 gamepads concurrently (`IN_GAMEPAD_MAX_PADS`), switches active control seamlessly to the last-used pad on deliberate button/trigger/stick activity, and releases all held synthetic inputs cleanly on handover so buttons/sticks never stick.
   - Detects Steam Input / DS4Windows / ViGEm virtual-twin duplicate devices (`IN_Policy_IsVirtualTwinEcho`) and suppresses duplicate echoed reports without blocking legitimate secondary controllers.
   - Auto-pauses active single-player sessions (`cl.maxclients == 1 && !cls.demo.playback`) when the active gamepad disconnects while displaying a clear HUD toast, and surfaces a non-intrusive low-battery HUD notice (`<= 15%`) when reported by SDL3 power telemetry.
4. **Built-In RmlUi On-Screen Keyboard (`ui_onScreenKeyboard`) & Interactive Controller Test Panel (`src/client/ui_rmlui/`, `src/client/ui/q2pro.menu`):**
   - Built an embedded zero-asset vector RmlUi On-Screen Keyboard (`ui_onScreenKeyboard`: `auto|on|off`) supporting QWERTY/Shift/Symbols layers, gamepad D-pad/stick navigation, mouse click, and direct input into both RmlUi text fields (save names, player name, server IP/password) and the in-game console edit line (`ui_osk_toggle` / `KB` button).
   - Added Settings → Controls → **Controller Test Panel** rendering live SDF circular left/right stick arenas with inner deadzone and outer-rim rings, L2/R2 (LT/RT) amber travel bars, 16 lit active-family glyph pills (PlayStation / Xbox / Switch / Steam Deck), 16-bin live gyro yaw/pitch sparkline trace with drift-stability readout, and per-motor rumble buttons (`Low`, `High`, `LT`, `RT`, `Test All`) plus `Calibrate Gyro`, `Flick Stick`, and `Default Binds`.
   - Exposed `in_lateLook` and `ui_onScreenKeyboard` in both Classic (`q2pro.menu`) and Modern RmlUi (`settings.rml` Tab 5 Controls).

## Automated & Live Verification Evidence

| Check / Target | Platform / Arch | Result | Key Evidence |
| --- | --- | --- | --- |
| `input_policy_tests` | Win64, Win32 (`-Dwerror=true`), WSL2 Linux x64 | **PASS** | 8 kHz (8,000 reports/s) coalescing invariants, single-consumption late-look zero-drift proof, twin-remapper echo suppression, multi-pad handover release, SP disconnect auto-pause, low-battery edge triggers. |
| `gamepad_motion_tests` | Win64, Win32 (`-Dwerror=true`), WSL2 Linux x64 | **PASS** | Gravity-aligned gyro projection, RWS scaling, Flick Stick, outer-rim boost, gyro-dampened haptics. |
| `gamepad_virtual_tests` | Win64, Win32 (`-Dwerror=true`), WSL2 Linux x64 | **PASS** | Real `SDL_AttachVirtualJoystick` multi-pad attach/handover, disconnect SP auto-pause, and synthetic telemetry snapshot verification. |
| `rmlui_core_tests` | Win64, Win32 (`-Dwerror=true`), WSL2 Linux x64 | **PASS** | RmlUi OSK open/type/backspace/commit/console routing, Controller Test Panel telemetry binding (`gp_btn_0..15`, stick/trigger/gyro), zero RmlUi parse/data-model warnings. |
| Live `fntech2.exe` (`q2re`, OpenGL, windowed) | Windows x64 (`RTX 4060 Laptop`) | **PASS** | `inp03_controller_panel_gl.png` (`92,328 B`): PlayStation glyph family, crisp SDF circular stick arenas + deadzone rings, `L2 62%` / `R2 88%` amber fill bars, lit `Cross`/`Tri`/`R1`/`R2` pills, 16-bin gyro trace, `inputStats` telemetry verified. |
| Live `fntech2.exe` (`q2re`, Vulkan, windowed) | Windows x64 (`RTX 4060 Laptop`) | **PASS** | `inp03_controller_panel_vk.png` (`91,538 B`): Xbox glyph family, pixel-matched OpenGL/Vulkan SDF rendering; `inp03_osk_console_vk.png` (`53,495 B`): built-in RmlUi OSK docked under Vulkan console with `ON_SCREEN_KEYBOARD shown=1 console=1`. |

## Gate Verdict

**`INP-03` — CLOSED** (15 December 2026). All acceptance conditions — asset-free unit tests, real `SDL_AttachVirtualJoystick` multi-pad tests, cross-platform Win64/Win32/Linux clean builds, and visually verified OpenGL & Vulkan captures of the Controller Test Panel and RmlUi On-Screen Keyboard — passed cleanly.
