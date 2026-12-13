# AUD-02 Implementation & Windows Live Verification Record

> **Development status:** Implementation and Windows x64 (`win64-dev`) / Windows x86 (`win32-dev`) automated & live verification record for `AUD-02` (13 December 2026). All three `AUD-02` implementation pillars are landed and verified on Windows (`q2re` OpenGL/Vulkan and classic `q2` x86 retail `gamex86.dll`); `AUD-02` remains **Partial** until Linux live hotplug, device-switch, and HRTF qualification runs are recorded.

## 1. Scope implemented

1. **Seamless OpenAL Soft Output Hotplug, Live Reopen, & Device Enumeration (`src/client/sound/qal_hotplug.h`, `qal_hotplug.c`, `qal.h`, `qal.c`, `al.c`, `main.c`):**
   - Added pure, unit-testable OpenAL device-list parser (`QAL_ParseDeviceList`, `QAL_DeviceListContains`), readable device label formatter (`QAL_FormatDeviceDisplayName`, stripping OpenAL Soft's verbose `"OpenAL Soft on "` prefix while preserving the exact raw OpenAL specifier in `al_device`), HRTF attribute builder (`QAL_BuildHrtfAttribs`, `QAL_HrtfStatusToString`), and deterministic hotplug state machine (`QAL_EvaluateHotplug`, `QAL_NoteReopenResult`).
   - Integrated `ALC_SOFT_system_events` (`alcEventIsSupportedSOFT`, `alcEventControlSOFT`, `alcEventCallbackSOFT`) using strictly lock-free atomic event flags on the background notification thread, paired with `ALC_EXT_disconnect` (`ALC_CONNECTED` polling) and `ALC_SOFT_reopen_device` (`alcReopenDeviceSOFT`) + `ALC_SOFT_HRTF` (`alcResetDeviceSOFT`).
   - Cleanly deregisters system event callbacks and disables subscribed events in `QAL_Shutdown()` before closing devices or freeing external drivers.
   - Startup unavailable-device resilience: if a saved `al_device` is unplugged at startup, `QAL_Init()` falls back gracefully to System Default (`NULL`) and tracks `fallback_to_default` so plugging that preferred device back in mid-session automatically migrates audio back to it.
   - Live device switching (`al_device`), live HRTF switching (`al_hrtf` `0` Off / `1` Auto / `2` Force Headphones), and live OS default device migration run without `snd_restart` (and poll even when unfocused so Alt+Tab device changes migrate immediately).
   - Added `al_devices` and `snd_devices` console commands, `AL_HRTF_STATUS` / `AL_HOTPLUG` / `AL_DOPPLER` reporting in `soundinfo`, and archived `al_device`, `al_hrtf`, `al_reverb`, `s_enable`, `s_underwater`, `s_auto_focus`, `s_doppler`, and `s_bsp_soundpos`.
2. **Spatial Audio Controls & Complete Classic + Modern Audio UI (`src/client/sound/al.c`, `dma.c`, `entities.c`, `src/client/ui/`, `src/client/ui_rmlui/`):**
   - Added OpenAL Doppler (`alDopplerFactor`, `alSpeedOfSound`, `s_doppler`, `s_doppler_factor`, `s_doppler_speed`) with teleport-clamped listener and per-source velocities (zeroed when `s_doppler 0`).
   - Added `s_bsp_soundpos` (`CVAR_ARCHIVE`, default `1`) backed by `S_ComputeBModelSoundOrigin()` in `CL_GetEntitySoundOrigin()` so classic `q2` brush-model machinery/doors use nearest-point AABB spatialization by default (`0` restores exact 1997 bounding-box midpoint behavior; `q2re` keeps its retail `cl.csr.extended` nearest-point contract).
   - Added `DMA_PauseRawSamples()` and an `!s_active` guard in `DMA_Update()` so Software DMA matches OpenAL Soft on focus loss (`s_auto_focus`) and `ogg pause`.
   - Added dynamic `MTYPE_AUDIO_DEVICE` (`audiodevice`) control to classic UI and expanded `begin sound` in `src/client/ui/q2pro.menu` with Sound Engine, live Output Device, HRTF, EFX Reverb, Underwater, Doppler, BSP Nearest Sound, Background Audio, Volumes, Music Playback/Shuffle/Ignore Track 0/Now Playing HUD, Ambient Sounds, Chat Beep, and Latency.
   - Wired live `enum_audio_devices` and `get_now_playing` through `rml_bridge.h`/`rml_host.c`/`rml_runtime.cpp`, exposing all Audio & Soundtrack controls plus a live **Now Playing** (`Prev` / `Play / Pause` / `Next`) control strip in Modern Settings Tab 3 and a dynamic `hud_now_playing` chip in `hud.rml` while preserving zero-layout-at-rest (`UXLN-06`).
3. **Soundtrack Ergonomics & "Now Playing" HUD (`src/client/sound/ogg.c`, `src/client/screen.c`):**
   - Added `ogg_ignoretrack0` (`CVAR_ARCHIVE`, default `0`) so maps requesting track `0` do not interrupt active soundtrack playback (and can begin shuffled playback when `ogg_shuffle 1`).
   - Added `ogg_showtrack` (`CVAR_ARCHIVE`, default `1`: `0` Off, `1` 4.5 s fade toast, `2` Always On), FFmpeg container + stream tag extraction (`artist` - `title` with placeholder `"Unknown Artist"` / `"TrackNN"` cleanup), `OGG_GetNowPlaying()`, `ogg prev`, `ogg list`, deterministic sorted playlist stepping for `ogg next`/`ogg prev`, and automatic `SwrContext` resampler reconfiguration if a reopened output device changes native sample rate.
   - Added classic HUD `SCR_DrawNowPlaying()` in `src/client/screen.c` (covering both Quake II and Quake 1 profiles when Modern HUD is off).

## 2. Verification evidence

### Automated builds & unit tests
- **Windows x64 (`meson/build/win64-dev`, MSVC 19.50 x64):** `meson compile` clean (0 warnings, 0 errors); `meson test` **18 / 18 passed** (including new `audio_hotplug_tests` and extended `rmlui_core_tests`).
- **Windows x86 (`meson/build/win32-dev`, MSVC 19.44 x86):** `meson compile` clean (0 warnings, 0 errors); `meson test` **18 / 18 passed** (including `audio_hotplug_tests` and `rmlui_core_tests`).
- **Python contract suite:** `tests/openal_source_tests.py` (5/5 passed), `tests/roadmap_contract_tests.py`, `tests/docs_links_tests.py`, `tests/generate_docs_tests.py`, `tests/online_provider_source_tests.py` — **17 / 17 passed**.

### Live Windows windowed runtime probes (`vid_fullscreen 0`, isolated `.tmp/aud02/`)
1. **`q2re` (`win64-dev`, OpenGL, Steam `rerelease/`, stock `game_x64.dll`):**
   - `soundinfo`: `OpenAL Soft 1.24.3`, `48000 Hz`, `AL_HRTF_STATUS`, `AL_HOTPLUG: enabled (seamless reopen)`, `AL_DOPPLER: enabled`, `64` sources.
   - `al_devices`: enumerated 4 live Windows playback endpoints with `*` marking active `Headphones (Realtek(R) Audio)`.
   - Live `al_hrtf` `0 -> 1 -> 2 -> 0`: seamless `alcResetDeviceSOFT` updates (`disabled` -> `enabled` -> `enabled` -> `disabled`) with zero `snd_restart`.
   - Live `al_device` switching: switched live via `alcReopenDeviceSOFT` from `Headphones (Realtek(R) Audio)` -> `Speakers (Realtek(R) Audio)` -> unavailable `"Nonexistent USB Headset Test"` (warned cleanly and fell back to `Headphones (Realtek(R) Audio)` with zero crash or sound loss) -> `""` System Default.
   - Soundtrack (`37` OGG tracks discovered): `ogg list`, `ogg play track02` (`Now playing: Track 02 [OGG]`), `ogg next` (`Track 03 [OGG]`), `ogg prev` (`Track 02 [OGG]`).
   - Engine `screenshotpng` verified Modern Audio Settings Tab 3 (`Track 02 [OGG]`, `Prev`/`Play / Pause`/`Next`, `OpenAL Soft`, `System Default`, `70%`/`100%` volumes) and in-game `base1` Modern HUD (`NOW PLAYING: Track 02 [OGG]`).
2. **`q2` classic (`win32-dev` x86, Steam `baseq2/`, stock retail 32-bit `gamex86.dll`, OpenGL, Classic UI):**
   - Loaded retail `gamex86.dll` on `base1` (Protocol `36` loopback), verified `al_devices`, live `al_hrtf` `0 -> 2 -> 1`, live `al_device` switch to `Speakers (Realtek(R) Audio)` and back to System Default, `s_bsp_soundpos 0/1`, and clean-room 10 s synthetic `.wav` playback (`Track 02 [WAV]`).
   - Engine `screenshotpng` verified Classic `Sound Setup` menu (`output device`, `HRTF 3D audio`, `EFX reverb`, `Doppler effect`, `BSP nearest sound`, `background audio`, `ignore track 0`, `now playing HUD`) and in-game classic HUD top-right `NOW PLAYING: Track 02 [WAV]` toast.
3. **`q2re` (`win64-dev`, Vulkan on RTX 4060, Software DMA switch):**
   - Switched live OpenAL Soft (`48000 Hz`) -> Software DMA (`s_enable 1; snd_restart`, DirectSound `44100 Hz`) -> `ogg play track02` -> `ogg pause 1` (`paused`) -> `ogg pause 0` -> back to OpenAL Soft (`s_enable 2; snd_restart`), exiting cleanly with code `0` and zero `TAG_SOUND` leaks.

## 3. Remaining qualification before closing `AUD-02`
- Record live Linux x64 (PipeWire / PulseAudio / ALSA) OpenAL hotplug, device-switch, and HRTF verification across `q2` and `q2re`.
