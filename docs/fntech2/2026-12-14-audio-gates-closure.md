# 2026-12-14 — Audio Gates Closure (`AUD-01`, `AUD-02`, `AUD-03`, `AUD-04`)

> **Development status:** This record documents the complete implementation,
> automated unit & offscreen OpenAL Soft `ALC_SOFT_loopback` PCM DSP testing,
> and live Windows (x64 & x86) + WSL2 Linux x64 runtime verification closing
> all four audio roadmap gates (`AUD-01`, `AUD-02`, `AUD-03`, and `AUD-04`).
> Non-audio compatibility gates (such as physical controller hardware sign-off
> `INP-01` and full manual campaign playthroughs) remain tracked separately in
> [`COMPATIBILITY.md`](COMPATIBILITY.md).

## Scope

Closed all remaining audio system gates across the fnTech2 roadmap:

1. **`AUD-01` (P1, 1.0 gate):** OpenAL Soft spatial 3D attenuation, HRTF,
   EFX environmental reverb (`al_reverb`, `sound/default.environments`, per-map
   `<mapname>.environments`), `PF_LocalSound`, Ogg/Vorbis/FLAC/Opus/MP3/WAV
   soundtrack playback (`ogg_loop_count`, `ogg_ambient_track`,
   `CS_CD_LOOP_COUNT`), Software DMA / SDL3 fallback, mid-game output hotplug
   and disconnect recovery, and sustained leak-free stability across `q2` and
   `q2re` on Windows (x64 + x86) and Linux x64.
2. **`AUD-02` (P2):** Cross-platform completion of live OpenAL Soft hotplug
   recovery, live device switching, HRTF switching, Doppler, classic
   `s_bsp_soundpos`, soundtrack UX, and Classic/Modern Audio Settings UIs via
   live Linux x64 PulseAudio hotplug verification (extending the Windows
   verification recorded in [`2026-12-13-aud02-hotplug-audio-ux.md`](2026-12-13-aud02-hotplug-audio-ux.md)).
3. **`AUD-03` (P2):** Clean-room spatial acoustic realism across all profiles
   (referencing sister engine `fnTech3` `GPL-2.0-or-later` design):
   - Smooth ray-traced wall, door, and liquid sound occlusion (`s_alOcclusion`,
     `s_alOcclusionStrength`) with surface-normal escape bias (`<= 4` units) so
     wall-impact explosions remain unmuffled, perpendicular 1/5-ray probe fans,
     and cross-profile Q2 (`CM_BoxTrace`/`CM_PointContents`) + Q1/Hexen II
     (`Q1_CL_AudioLineTrace`/`Q1_CL_AudioPointContents`) world queries.
   - Per-source distance air absorption (`s_alAirAbsorption` with
     `AL_METERS_PER_UNIT = 0.0254f`) and frame-1 projectile Doppler
     (`s_doppler`, `s_alDopplerFactor`, `s_alDopplerSpeed` synced with
     `s_doppler_factor`/`s_doppler_speed`).
   - Explicit speaker output modes (`s_alOutputMode`:
     `auto|headphones|speakers|quad|5.1|6.1|7.1` via `ALC_SOFT_output_mode`),
     named HRTF profile selection (`s_alHrtfId`, `s_alListHrtfs` via
     `alcGetStringiSOFT`), and strict `SND_BUS_UI_DRY` isolation across both
     OpenAL Soft (bypassing EFX direct/wet filters and underwater filter) and
     Software DMA (two-pass painting after `underwater_filter`).
   - Standalone offline BSP Acoustic Zone Compiler
     (`tools/audiozones/fntech2_audiozonesc.c`, `fntech2-audiozonesc`) and
     `FQAZ` v1/v2/v3 `.azb` runtime sidecar loader/evaluator
     (`src/client/sound/audio_zones.{h,c}`, `s_alAudioZones`, `s_alZoneInfo`,
     supporting Quake II `IBSP` v38, Q2RE `QBSP`, Quake 1 `BSP29`/`2PSB`/`BSP2`,
     `.audiozones` text scripts, `--merge`, `--dump`, and `--audit`), with
     automatic runtime ray-probe EFX fallback when no `.azb` is present.
4. **`AUD-04` (P2):** Clean-room audio memory resilience, async stream decoding,
   and universal accessibility subtitles:
   - Aggregate audio payload and stream budgets (`s_memoryBudgetMB`: `64` MB
     default on 64-bit / `32` MB on 32-bit, `listSounds`, `snd_trim`,
     `S_TrimMemory`, `S_GetResidencyStats` ready for `PERF-13`), LRU eviction
     prioritizing prior-level then oldest idle samples while strictly
     preserving active/in-use voices (`src/client/sound/budget.{h,c}`).
   - OS `SDL_EVENT_LOW_MEMORY` handler (`src/unix/video/sdl.c`) invoking
     `S_TrimMemory(true)` alongside 32-bit VA memory-pressure scaling.
   - Worker-thread Ogg/Vorbis/FFmpeg stream block decoding
     (`s_asyncStreamDecode 1`, 3-block `4096`-sample lookahead ring in
     `src/client/sound/stream_async.{h,c}` scheduled via `PERF-12`
     `Jobs_SubmitList` + generation-tagged `job_cancel_token_t` cancellation,
     with synchronous `0` fallback).
   - Universal playback-driven dialogue subtitles / closed captions
     (`src/client/sound/subtitles.{h,c}`, `cl_subtitles 0|1|2`,
     `cl_subtitles_hold`, `cl_subtitles_scale`, `snd_subtitles_reload`,
     `subtitle_test`, strict `<= 512 KiB` `captions/<profile>.json` +
     `captions/default.json` packs, automatic *Heretic II* `levelmsg.txt` voice
     indexing, `$loc` localization via `Loc_Localize`, non-overlapping Classic
     HUD + Modern RmlUi `.hud-subtitles` dock) and independent dialogue bus
     volume (`s_dialogueVolume`, `[VO]` tagging).

## Additional defects discovered and fixed during verification

- **Stale OpenAL sample rate after hotplug reopen (`src/client/sound/qal.c`):**
  `QAL_PollHotplug()` previously did not call `qal_refresh_sample_rate()` after
  `alcReopenDeviceSOFT`/`alcResetDeviceSOFT`, leaving `QAL_GetSampleRate()`
  stale if the new endpoint used a different rate (e.g. `44100 Hz` ↔ `48000 Hz`).
- **Linux OpenAL Soft 1.23.x hotplug polling fallback (`src/client/sound/qal.c`):**
  System OpenAL Soft `1.23.1` on Ubuntu 24.04 LTS lacks `ALC_SOFT_system_events`
  (introduced in `1.24.0`), and PulseAudio's `module-rescue-streams` keeps
  `ALC_CONNECTED == ALC_TRUE` when a configured sink is unloaded. Added 250 ms
  `ALC_ALL_DEVICES_SPECIFIER` membership polling in `QAL_PollHotplug()` when
  `!qal_system_events_active`, enabling seamless unplug fallback and replug
  restoration on OpenAL Soft 1.23.x Linux distros too.
- **Linux SDL3 PipeWire-absent audio fallback (`src/unix/sound/sdl.c`):**
  Added single-driver retry (`pulseaudio`, `alsa`, `dsp`) when default SDL3
  audio init fails without an explicit `SDL_AUDIO_DRIVER` hint (preserving the
  original error message if no compiled fallback succeeds).
- **Quake 1 runtime reverb probe timing (`src/client/sound/al.c`):**
  Switched `AL_EstimateDimensions()` from `cl.time` to `cls.realtime` and added
  Q1 hull-0 trace/point-contents routing so `.azb` zones, occlusion, underwater
  filtering, and runtime ray-probe EFX work natively on `q1`/`q1re`/`qw`/`hexen2`/`hw`.

## Build and automated test verification

| Target / Suite | Compiler & Environment | Result |
| --- | --- | --- |
| Windows x64 (`meson/build/win64-dev`) | MSVC 19.50.35724 x64, OpenAL Soft `1.24.3`, SDL3 `3.4.22`, `-Dwerror=true` | Clean build (`0` warnings), **`36 / 36` Meson tests PASS** (`audio_hotplug_tests`, `audio_dsp_loopback_tests`, `presets_tests`, `rmlui_core_tests`, `core_features_tests`, etc.) |
| Windows x86 (`meson/build/win32-dev`) | MSVC 19.44.35222 x86, OpenAL Soft `1.24.3`, SDL3 `3.4.22`, `-Dwerror=true` | Clean build (`0` warnings), **`36 / 36` Meson tests PASS** |
| WSL2 Linux x64 (`/var/tmp/fntech2-linux-build`) | Ubuntu 24.04 GCC 13.3.0, system OpenAL Soft `1.23.1`, SDL3 `3.4.22` | Clean build of `fntech2`, `fntech2.ded`, `fntech2-audiozonesc`, `baseq2/gamex86_64.so`, and all audio/UI/core test targets (`0` warnings in modified/added files); `audio_hotplug_tests`, `audio_dsp_loopback_tests`, `presets_tests`, `rmlui_core_tests`, `core_features_tests` **ALL PASS** |
| Python source contract suite | Python 3.11 / pytest 9.0.2 | `tests/openal_source_tests.py` **`7 / 7` PASS**, `tests/docs_links_tests.py` **PASS**, `tests/generate_docs_tests.py` **`3 / 3` PASS** |

### Objective OpenAL Soft `ALC_SOFT_loopback` PCM DSP measurements (`audio_dsp_loopback_tests`)

Rendered 48 kHz 16-bit stereo PCM waveforms offscreen through OpenAL Soft's
real mixer, HRTF, EFX reverb, EFX low-pass filters, air absorption, and Doppler
engine on both **Windows x64/x86 (OpenAL Soft 1.24.3)** and **Linux x64
(OpenAL Soft 1.23.1)**:

| Acoustic invariant | Windows x64 (ALSOFT 1.24.3) | Linux x64 (ALSOFT 1.23.1) | Pass criterion |
| --- | --- | --- | --- |
| HRTF activation (`ALC_HRTF_STATUS_SOFT`) | `1` (`enabled`) | `1` (`enabled`) | Enabled on stereo loopback |
| 3D left source panning (`-120, 0, -40`) | `L=0.1429`, `R=0.0646` | `L=0.1429`, `R=0.0646` | `L > 1.35 × R` |
| 3D right source panning (`+120, 0, -40`) | `L=0.0653`, `R=0.1430` | `L=0.0653`, `R=0.1430` | `R > 1.35 × L` |
| Distance attenuation (`50u` vs `600u`) | `0.1940` vs `0.0216` (`-19.1 dB`) | `0.1940` vs `0.0216` (`-19.1 dB`) | `near > 3.0 × far` |
| Wall occlusion 6 kHz EFX low-pass | `open=0.1191` vs `occ=0.0102` (`-21.3 dB`) | `open=0.1191` vs `occ=0.0102` (`-21.3 dB`) | `open > 3.5 × occluded` |
| Air absorption 6 kHz (`factor=0` vs `8`) | `0.00665` vs `0.00062` (`-20.6 dB`) | `0.00665` vs `0.00062` (`-20.6 dB`) | `abs0 > 1.4 × abs8` |
| EFX reverb tail vs `SND_BUS_UI_DRY` | `world=0.14250` vs `ui_dry=0.00002` | `world=0.07562` vs `ui_dry=0.00002` | `world > 0.005`, `ui_dry < 0.0005` |
| Doppler (`1000 Hz`, `±2000 u/s`, `c=13516`) | `+1176.0 Hz` / `-872.0 Hz` | `+1176.0 Hz` / `-872.0 Hz` | `approach > 1080 Hz`, `recede < 920 Hz` |
| Dialogue bus gain (`1.0` vs `0.25`) | `0.2431` vs `0.0631` (`-11.7 dB`) | `0.2431` vs `0.0631` (`-11.7 dB`) | `full > 3.0 × low` |

## Offline BSP Acoustic Zone Compiler (`fntech2-audiozonesc`) verification

Executed on both Windows x64 (`fntech2-audiozonesc.exe`) and WSL2 Linux x64
(`fntech2-audiozonesc`) against read-only retail maps:

| Retail BSP | Format | Compiled `.azb` | Zones / Portals | Non-reciprocal / Oversized | Coverage (`2000` samples) |
| --- | --- | --- | --- | --- | --- |
| Quake II `maps/base1.bsp` (`1.99 MB`) | `IBSP` v38 | `11,434 B` (`v3`) | `73` zones / `120` portals | `0` / `0` | `32.1%` (`555/1728`) |
| Quake II Rerelease `maps/mgu1m1.bsp` (`23.8 MB`) | `QBSP` v38 | `12,305 B` (`v3`) | `64` zones / `156` portals | `0` / `0` | `51.3%` (`887/1728`) |
| Quake 1 `maps/START.BSP` (`303 KB`) | `BSP29` | `692 B` (`v3`) | `4` zones / `8` portals | `0` / `0` | `68.2%` (`1179/1728`) |

## Live Windows & Linux runtime verification

All probes ran with isolated `homedir` under `.tmp/aud_verify/` or
`/var/tmp/fntech2-aud-linux/` (read-only retail installs) and `+set vid_fullscreen 0`.

1. **Windows x64 `q2re` (OpenGL & Vulkan, retail Steam `game_x64.dll`, `base1`):**
   - Enumerated 4 live WASAPI endpoints (`Headphones (Realtek(R) Audio)`,
     `Speakers (Realtek(R) Audio)`, `Speakers (Steam Streaming Microphone)`,
     `Speakers (Steam Streaming Speakers)`), `48000 Hz`, `AL_HOTPLUG: enabled (seamless reopen)`,
     `s_alListHrtfs` → `[0] Built-In HRTF`.
   - Verified live `s_alOutputMode` (`auto` → `headphones` → `speakers` → `5.1` → `auto`),
     live `al_hrtf` (`0` → `2` → `1`) + `s_alHrtfId`, live `al_device` switching
     between Realtek Speakers (Auto HRTF `disabled`) and Realtek Headphones
     (Auto HRTF `enabled`, `Built-In HRTF`), and graceful fallback when requesting
     a nonexistent device (`OpenAL: could not open 'Nonexistent Audio Endpoint 9999'; falling back to system default.`).
   - Verified live `.azb` loading (`73 zones from maps/base1.azb`, active zone
     `bsp_stone-room_045`, portal blend `-> bsp_stone-room_021 (49.0%)`).
   - Verified async OGG soundtrack playback (`s_asyncStreamDecode 1`, `Now playing: Track 10 [OGG]`,
     `0.10 MiB stream ring`), LRU memory trim (`s_memoryBudgetMB 1; snd_trim`:
     `freed 4.88 MiB`, `120`–`121` idle evictions while preserving active `*[3D]`/`*[UI]` voices),
     DirectSound Software DMA fallback (`44100 Hz`, 16-bit stereo) ↔ OpenAL Soft
     re-init, and zero `TAG_SOUND` leaks on clean exit.
   - Verified playback-triggered captions (`captions/q2re.json`, `play misc/pc_up.wav`)
     via engine `screenshotpng` captures across Classic HUD, Modern RmlUi HUD
     (both OpenGL and Vulkan), Classic Sound Setup menu, and Modern RmlUi Tab 3
     Audio Settings.
2. **Windows x86 `q2` (`win32-dev`, retail 32-bit `E:\Games\q2Clean\baseq2\gamex86.dll`, `base1`):**
   - Verified OpenAL Soft WASAPI `48000 Hz` (`headphones (HRTF)`), `base1.azb`
     active zone `bsp_hallway_055` with `46.0%` portal blend to `bsp_stone-room_054`,
     `s_memoryBudgetMB 1; snd_trim` (`54` evictions preserving active `*[3D] sound/world/amb2.wav`),
     and live DirectSound (`44100 Hz`) ↔ OpenAL Soft round-trip.
3. **Windows x64 `q1` (`E:\Games\Quake`, `start`):**
   - Verified OpenAL Soft `48000 Hz`, `start.azb` active zone `bsp_hall_002` with
     `22.9%` portal blend to `bsp_hall_000`, Q1 hull-0 occlusion path, `captions/q1.json`
     playback-triggered subtitle rendered cleanly above the classic Quake status bar
     (`aud_q1_hud_subtitles.png`), and clean shutdown.
4. **Windows x86 `heretic2` (`win32-dev`, `E:\Games\Heretic II`):**
   - Verified automatic native voice caption indexing from retail `Htic2-0.pak`
     `levelmsg.txt` (`Subtitles: indexed 46 Heretic II levelmsg.txt voice captions`)
     and runtime ray-probe EFX fallback (`AL_AUDIO_ZONES: none (runtime ray-probe fallback)`).
5. **WSL2 Linux x64 (`q2` with native `gamex86_64.so`, `q2re`, and `q1`):**
   - Verified live PulseAudio (`RDP Sink` + dynamically created `fnTech2_Hotplug_Test_Sink`
     via `libpulse.so.0` `module-null-sink`), `44100 Hz`, `Available HRTF profiles (2)`
     (`[0] Default HRTF`, `[1] Built-In HRTF`), live `s_alOutputMode`
     (`headphones` → `speakers` → `5.1` → `auto`), live `al_hrtf 0/1/2`, and live
     `al_device` switching.
   - **Verified genuine OS-level hotplug unplug & replug on both `q2` and `q2re`:**
     unloading the active `fnTech2_Hotplug_Test_Sink` PulseAudio module while
     playing triggered automatic migration (`OpenAL: migrated playback to RDP Sink`)
     with HRTF preserved and zero `snd_restart`; reloading the sink automatically
     restored `fnTech2_Hotplug_Test_Sink` (`OpenAL: switched output device to fnTech2_Hotplug_Test_Sink`).
   - Verified Linux `.azb` zone evaluation (`base1.azb` `bsp_stone-room_021` ->
     `bsp_hall_009` `38.5%` on `q2`; `start.azb` `bsp_hall_002` -> `bsp_hall_000`
     `22.9%` on `q1`), Linux `s_memoryBudgetMB 1; snd_trim` (`53` idle evictions,
     `freed 1.72 MiB`), and SDL3 Software DMA mixer round-trip (`Using SDL 3.4.22
     audio driver: dummy`, 2ch / 16-bit / 44100 Hz / 16,384 samples pumped, clean
     return to OpenAL Soft; note: the WSL2 build's SDL3 subproject was built
     without `libpulse-dev`/`libasound2-dev` headers so only `pipewire` and
     `dummy` SDL3 audio backends were compiled, while OpenAL Soft operated live
     against PulseAudio).

## Scope notes and honest caveats

- Quantitative acoustic DSP verification (panning, attenuation, HRTF, EFX
  reverb tail, UI dry-bus isolation, wall occlusion low-pass, air absorption,
  Doppler pitch shift, and dialogue gain) was measured directly on rendered PCM
  waveforms via OpenAL Soft `ALC_SOFT_loopback` across both Windows and Linux,
  paired with live WASAPI and PulseAudio endpoint/hotplug verification.
  Automated testing cannot replace subjective human listening judgment for
  artistic mix balance on external speakers/headphones.
- Unrelated pre-existing repository issues noted outside this task's scope:
  `docs/fntech2/2026-12-14-rend10-pbr-materials-and-ibl.json` omits the
  `"record"` field expected by `tests/roadmap_contract_tests.py`, and
  `tests/ufoai_compat_tests.cpp:279-281` fails to compile under Linux GCC 13
  (`error: taking address of temporary array`).
