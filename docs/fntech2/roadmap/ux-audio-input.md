# Audio, input, UI, and launcher

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished compatibility release. See the [compatibility ledger](../COMPATIBILITY.md).

Part of the [fnTech2 development roadmap](../ROADMAP.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions, and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [`src/client/sound/`](../../../src/client/sound/main.c), [`src/unix/sound/sdl.c`](../../../src/unix/sound/sdl.c), [`src/unix/video/sdl.c`](../../../src/unix/video/sdl.c), [`src/client/cgame.c`](../../../src/client/cgame.c), [`src/client/screen.c`](../../../src/client/screen.c), [`src/client/ui/`](../../../src/client/ui/ui.c), and [`src/client/wheel.c`](../../../src/client/wheel.c).

## AUD, INP, and UXLN completion checkpoints

**Estimate: 40% (AUD) / 0% (INP) / 55% (UXLN); 0 / 1 AUD, 0 / 1 INP, and 0 / 2 UXLN tasks closed.** OpenAL Soft EFX reverb caching/per-map overrides (`#9`, `#19`), `ogg_loop_count`/`ogg_ambient_track` (`#21`), SDL3 WASAPI audio fixes (`df658279`), upgraded Q2RE wheels & optical bokeh DOF (`f7ae7bc2`), standalone native SDL3 + Dear ImGui `fntech2-launcher` (`a0b6112b`), HUD `\n` newlines (`#11`), and unified `common/aspect.h` UI scaling (`01faf568`) are committed. Open: audio listening/device-lifecycle sign-off, SDL3 controller/gamepad input (`#27`), launcher demo browser/QoL, full KFont UI/console expansion (`#23`), and cvar/menu docs (`#24`).

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| AUD-01 — Partial | Commits `0f2e0eb1` (`#9`, `#19`, `#21`), `54e36278` (`#8` `PF_LocalSound`), and `df658279` (SDL3 `SDL_AudioStream` float/WASAPI fix) landed with unit/source tests. | Conduct physical listening, spatial attenuation, EFX reverb transition, Ogg music loop, DMA fallback, and audio device hotplug/loss qualification on `q2` and `q2re` (Windows and Linux) and record dated audio evidence. |
| INP-01 — Not started | Bundled SDL3 `3.4.22` compiles with HIDAPI and RawInput controller support (`df658279`). | Implement SDL3 gamepad discovery, hotplug, stick response curves, deadzones, trigger/button bindings, menu/weapon-wheel navigation, and optional rumble (`#27`), keeping mouse/keyboard input unchanged. |
| UXLN-01 — Partial | Commit `a0b6112b` landed native SDL3 + Dear ImGui `fntech2-launcher` (`src/launcher/`, `-Dbuild-launcher`) with Steam/GOG/Xbox/local/manual discovery validated via `Com_ProbeGameProfileMarkers`, dark/light themes, architecture badges, and `launcher_core_tests` ([Blendo & manager verification](../2026-12-11-game-management-and-blendo-verification.md)); commit `f7ae7bc2` upgraded Q2RE wheels & weapon bar. | Add demo playback/scrubbing browser and remaining independently authored QoL/accessibility UX polish. |
| UXLN-02 — Partial | Commit `0f2e0eb1` added `\n` HUD string support (`#11`) and `SCR_DrawKStringMultiStretch` `kfont->line_height`. | Fix `CG_SCR_FontLineHeight(scale)` and `CG_MeasureKFontWidth()` (`src/client/cgame.c:238-285`) missing `* scale`, expand KFont cleanly across menus/HUD/console (`#23`), document new/changed engine cvars and expose key controls in `fntech2.menu` (`#24`). |

## AUD, INP, and UXLN task evidence and acceptance

- [ ] **AUD-01 — P1, qualification and targeted implementation: OpenAL Soft spatial audio, EFX reverb, music, and device lifecycle.**
  Verify OpenAL Soft spatial 3D attenuation, EFX reverb (`al_reverb`, cached `sound/default.environments`, per-map `<mapname>.environments`), `PF_LocalSound`, Ogg Vorbis / PCM music playback (`ogg_loop_count`, `ogg_ambient_track`, `CS_CD_LOOP_COUNT`), and software DMA / SDL3 fallback across `q2` and `q2re` on Windows and Linux. Qualify audio device loss, hotplug recovery, and long-session stability without crackles, leaks, or hangs, and record dated evidence advancing the audio portions of `COMPATIBILITY.md`.
- [ ] **INP-01 — P1, implementation and qualification: SDL3 gamepad and controller input support (`#27`).**
  Implement SDL3 gamepad input across all four profiles: automatic controller discovery and hotplug, configurable stick deadzones/sensitivity/response curves, button and trigger bindings, weapon wheel/carousel and menu navigation, and clean mouse/keyboard handoff without altering mouse/keyboard behavior. Verify on real controller hardware (Xbox / PlayStation / standard SDL Gamepad) across `q2re` and classic `q2`.
- [ ] **UXLN-01 — P2, implementation: standalone SDL3 + Dear ImGui game discovery launcher, demo browser, and QoL UX.**
  Add an optional standalone SDL3 + Dear ImGui game discovery launcher mirroring `fnTech3-launcher` (discovering Steam, GOG, Microsoft Store, and user-supplied folders and validating every candidate strictly through `PROF-02`'s `Com_ProbeGameProfileMarkers`). Add independently authored quality-of-life improvements (demo browser and playback controls, accessible text/chat wrapping, widescreen/HUD polish) without breaking classic `fntech2.menu` or command-line startup.
- [ ] **UXLN-02 — P2, implementation: full KFont UI/HUD/console expansion (`#23`) and engine cvar/menu documentation (`#24`).**
  Fix KFont scaling defects in `src/client/cgame.c:238-285` (`CG_SCR_FontLineHeight` and `CG_MeasureKFontWidth` omitting `* scale`), expand KFont rendering cleanly across UI menus, console, and engine HUD components with classic `conchars` fallback (`#23`), and audit/document new and changed engine cvars in player guides while exposing essential graphics, audio, input, and profile controls in `fntech2.menu` (`#24`).
