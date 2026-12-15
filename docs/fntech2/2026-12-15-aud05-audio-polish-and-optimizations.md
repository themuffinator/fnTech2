# AUD-05: Audio Occlusion Fix, Optimizations, Mix Quality & Subtitle/HRTF Polish

> **Date:** 15 December 2026
> **Scope:** Closure of roadmap task `AUD-05` on branch `feat/aud05-audio-polish` across Windows x64, Windows x86 (`-Dwerror=true`), and WSL2 Linux x64 (GCC 13.3.0 `-Dwerror=true` for all `AUD-05` targets/objects + full `fntech2` / `fntech2.ded` link).
> **Companion data:** [`2026-12-15-aud05-audio-polish-and-optimizations.json`](2026-12-15-aud05-audio-polish-and-optimizations.json)

## 1. Summary of Changes

Building on closed `AUD-01`–`AUD-04` ([`2026-12-14-audio-gates-closure.md`](2026-12-14-audio-gates-closure.md)), `AUD-05` closes four audio engineering pillars while keeping `Vanilla / Purist` fallback and cross-profile isolation intact:

1. **Occlusion Smoothing Fix, Trace Budgeting, EFX Caching & Merged Autosound Acoustics (`src/client/sound/al.c`, `src/client/sound/acoustics.{h,c}`, `src/client/sound/sound.h`):**
   - Fixed `AL_ApplyChannelAcoustics()` so `S_Acoustics_SmoothOcclusion()` runs unconditionally every frame using `cls.frametime` (`AL_FrameDeltaSec()`), eliminating occlusion stalls during continuous strafing or `< 25 FPS` dips and removing cumulative `dt_ms` over-smoothing.
   - Added per-frame occlusion trace budgeting (`s_alOcclusionBudget`, default `12` channels/frame, `0` = unlimited) via `AL_PlanOcclusionBudget()` with round-robin fairness, fresh/loud/near priority (`S_Acoustics_ChannelTracePriority`), and audible-rolloff skip (`S_Acoustics_ShouldSkipAudibleOcclusion`).
   - Added per-channel EFX direct/wet filter, auxiliary-send, air-absorption, gain, and source-radius state caching (`AL_ApplyCachedEfxAndAir()`) with epsilon skipping (`0.0015f`) and live `soundinfo` telemetry (`uploads`, `cached_skips`).
   - Routed merged looping autosounds (`al_merge_looping`) through lightweight centroid 1-ray occlusion, air absorption, and cached EFX filters (`AL_ApplyMergedAutosoundAcoustics()`).
2. **Zero-Copy Async Streaming, Worker Track Open & Parallel SFX Preloading (`src/client/sound/stream_async.{h,c}`, `src/client/sound/ogg.c`, `src/client/sound/mem.c`, `src/client/sound/main.c`):**
   - Added zero-copy `S_AsyncStream_Peek()` / `S_AsyncStream_Consume()` on `s_async_stream_ring_t`, removing the 64 KiB `ogg_async_pop_buf` `memcpy` in `OGG_Update`.
   - Offloaded `avformat_open_input` / `avformat_find_stream_info` / `avcodec_open2` onto `PERF-12` workers (`ogg_open_worker_fn`, `ogg_dispatch_async_open`, `ogg_poll_async_open`, `ogg_open_cancel_and_wait`) with heap-owned `ogg_vfs_io_t` to eliminate main-thread track-switch hitches.
   - Added parallel level-load SFX decoding (`s_asyncSfxPreload`, default `1`) in `S_EndRegistration` via `S_PreloadRegisteredSounds()`, decoding WAV, IMA-ADPCM, and Ogg/Vorbis batches (`<= 64` items) across `PERF-12` workers while keeping OpenAL `alBufferData` uploads and Zone-allocated SoF `.adp` decode safely on the main thread.
3. **Acoustic Realism & Mix Quality (`src/client/sound/qal_hotplug.{h,c}`, `src/client/sound/qal.{h,c}`, `src/client/sound/al.c`, `src/client/sound/main.c`, `src/client/sound/ogg.c`, `src/client/entities.c`, `src/q1/q1_cl_main.c`, `src/client/presets.c`):**
   - Enabled OpenAL Soft `ALC_SOFT_output_limiter` (`s_alOutputLimiter`, default `1`) in `QAL_BuildDeviceAttribsEx()` and `alcResetDeviceSOFT()` / `alcReopenDeviceSOFT()`.
   - Hardened voice stealing (`S_PickChannelForBus` + `S_Acoustics_VoiceStealScore`) to protect `SND_BUS_UI_DRY` and `SND_BUS_DIALOGUE` voices and score world steal candidates by effective attenuated loudness, occlusion, listener ownership, and remaining lifetime.
   - Added optional gentle **dialogue ducking** (`s_dialogueDucking`, default `0.35` ≈ `-3.7 dB` on Balanced/Quality/Ultra, `0.0` on Vanilla/Retro) via `S_Acoustics_UpdateDuckingGain()` with fast ~120 ms attack and gentle ~450 ms release applied smoothly to world SFX and music.
   - Upgraded EFX reverb transitions to ping-pong 2-slot equal-power crossfading (`ALC_MAX_AUXILIARY_SENDS >= 2`, `AL_BeginReverbTransition`, `AL_SetReverbSlotGains`) with directional early reflections (`AL_EAXREVERB_REFLECTIONS_PAN` via `S_Acoustics_ComputeReflectionPan`).
   - Added `AL_EXT_SOURCE_RADIUS` (`AL_SOURCE_RADIUS`) derived from brush-model bounds (`CL_GetEntitySoundRadius` / `Q1_CL_GetEntitySoundRadius`) to soften close-range HRTF ear snaps on large machinery/waterfalls/doors.
   - Added smooth music fades (`s_musicFadeMs`, default `250`) on track start, pause, and unpause (`AL_SetStreamVolume`) plus Vorbis/Opus `LOOPSTART` / `LOOPLENGTH` / `LOOPEND` sample and `MM:SS.mmm` loop-point tag parsing (`S_Acoustics_ParseMusicLoopTags`).
   - Upgraded Doppler tracking to frame-time EMA velocity smoothing (`S_Acoustics_SmoothVelocity`, eliminating high-FPS integer-ms quantization and teleport spikes) and wired frame-1 snapshot velocity for `q1` / `q1re` / `qw` / `hexen2` / `hw` (`Q1_CL_GetEntitySnapshotVelocity`).
4. **Accessibility, Settings UI, Sidecars, Linux Deps & Residency Integration (`src/client/sound/subtitles.{h,c}`, `src/client/screen.c`, `src/client/ui/*`, `src/client/ui_rmlui/*`, `src/client/sound/audio_zones.{h,c}`, `tools/audiozones/fntech2_audiozonesc.c`, `docs/fntech2/captions/{q2,q1}.json`, `BUILD.md`, `.github/workflows/build.yml`):**
   - Upgraded Modern RmlUi HUD `.hud-subtitles` to 4 fixed-slot stacked lines (`hud_subtitle_line`, `hud_subtitle_line_1..3`, zero `data-for`, zero resting layout passes) and added off-screen `<` / `>` directional SFX cues (`cl_subtitles_directional`, `S_Subtitle_ComputeDirectionHint`, `S_Subtitle_FormatView`) across both Classic and Modern HUDs.
   - Exposed a live named HRTF dataset selector (`s_alHrtfId` populated via `S_EnumHrtfs()`) plus `s_alOutputLimiter`, `s_dialogueDucking`, `cl_subtitles_directional`, `s_musicFadeMs`, and `s_asyncSfxPreload` in both Classic `q2pro.menu` (`MTYPE_AUDIO_HRTF` / `audiohrtf`) and Modern RmlUi Settings Tab 3 (Audio).
   - Added playable-leaf coverage auditing (`AZB_AuditWithPoints()`, `--bsp <map.bsp>`) to `fntech2-audiozonesc` and shipped clean-room starter caption sidecar packs (`docs/fntech2/captions/q2.json`, `docs/fntech2/captions/q1.json`) coordinated for `REL-03`.
   - Added `libpulse-dev` and `libasound2-dev` alongside `libpipewire-0.3-dev` in `BUILD.md` and `.github/workflows/build.yml`.
   - Wired live `S_SyncResidencyToRenderer()` (`S_GetResidencyStats()` -> `R_AssetResidency_SetCategory(R_ASSET_CAT_AUDIO, ..., budget_bytes)`) into `PERF-13`'s unified `listAssetResidency` report (ready for `UXLN-09` profiler consumption).

## 2. Build & Automated Test Verification

| Platform / Arch | Build Directory | Compiler / Flags | OpenAL Soft | Automated Suites |
| --- | --- | --- | --- | --- |
| Windows x64 | `meson/build/win64-dev` (worktree) | MSVC `19.44.35222` (`/WX`, `-Dwerror=true`) | `1.24.3` | **39 / 39** Meson tests `OK` (`audio_hotplug_tests`, `audio_dsp_loopback_tests`, `rmlui_core_tests`, `presets_tests`, ...) |
| Windows x86 | `meson/build/win32-dev` (worktree) | MSVC `19.44.35222` (`/WX`, `-Dwerror=true`) | `1.24.3` | **39 / 39** Meson tests `OK` |
| WSL2 Linux x64 | `/var/tmp/fntech2-aud05-linux` | GCC `13.3.0` (`-Dwerror=true` on all `AUD-05` targets & objects; full `fntech2` 179 MB & `fntech2.ded` 20 MB linked) | `1.24.3` | **4 / 4** target suites `OK` (`audio_hotplug_tests`, `audio_dsp_loopback_tests`, `rmlui_core_tests`, `presets_tests`), Linux `rmlui_bench --json` `budgets_ok: true` (`max_cold_open_ms: 5.785`, `max_active_p95_ms: 1.0174`, `max_coalesced_draws: 14`, 4K HUD `4 draws / 492 verts`) |
| Python source & contract tests | Worktree root | Python `3.11.3` / `pytest 9.0.2` | — | **16 / 16** passed (`openal_source_tests.py` 8/8, `roadmap_contract_tests.py` 4/4, `docs_links_tests.py` 1/1, `generate_docs_tests.py` 3/3) |

> **Unrelated pre-existing Linux `-Dwerror=true` note:** Full-tree Linux GCC 13 `-Dwerror=true` hit pre-existing unrelated warnings in `inc/common/arena.h:15` (`-Werror=comment` on `scripts/*.arena`) and `src/ufoai/common/{cmodel,md4}.cpp` (`-Werror=class-memaccess`, `-Werror=dangling-pointer=`). Every `AUD-05` translation unit and test binary compiled cleanly under GCC 13 `-Werror` with zero warnings before linking the full Linux `fntech2` / `fntech2.ded` binaries.

## 3. OpenAL Soft PCM Loopback DSP Verification (`audio_dsp_loopback_tests`)

All 11 real OpenAL Soft `1.24.3` `ALC_SOFT_loopback` PCM render tests passed identically across **Windows x64**, **Windows x86**, and **WSL2 Linux x64**:

| DSP Verification Check | Measured PCM Output (`1.24.3`) |
| --- | --- |
| HRTF status | `enabled (1)` |
| Left / Right stereo panning RMS | Left `L=0.1429 R=0.0646` / Right `L=0.0653 R=0.1430` |
| Distance attenuation RMS (near vs far) | `0.1940` vs `0.0216` |
| 6 kHz wall occlusion low-pass RMS (open vs occluded) | `0.1191` vs `0.0102` (`-21.3 dB`) |
| 6 kHz air absorption RMS (`factor=0` vs `factor=8`) | `0.00665` vs `0.00062` |
| EFX reverb tail RMS (world vs `SND_BUS_UI_DRY`) | `0.14250` vs `0.00002` (`-77 dB` isolation) |
| 1 kHz Doppler pitch shift (approaching vs receding) | `1176.0 Hz` vs `872.0 Hz` |
| Dialogue bus scaling (`1.0` vs `0.25`) | `0.2431` vs `0.0631` |
| **AUD-05 Dialogue ducking (`s_dialogueDucking 0.35`)** | Unducked `0.2425` -> Ducked `0.1600` (`gain=0.656`, `-3.6 dB`) |
| **AUD-05 2-slot EFX ping-pong crossfade tail RMS** | `0.20719` (smooth non-zero dual-slot wet tail) |
| **AUD-05 `AL_EXT_SOURCE_RADIUS` L/R softening** | Point source `0.478` -> `radius=48` `0.917` |
| **AUD-05 `ALC_SOFT_output_limiter` 4× stacked hot mix** | `active=1`, clipped samples `0.07%` (vs hard digital clipping) |

## 4. Benchmarks, Compiler Audits & Live Runtime Probes

### 4.1 Playable-Leaf BSP Acoustic Zone Audits (`fntech2-audiozonesc --audit --bsp`)

Verified on both Windows x64 and WSL2 Linux x64 against retail BSPs extracted strictly to temporary `.tmp/aud05/`:

| Retail Map | Format | `.azb` Size | Zones / Portals | Non-Reciprocal / Oversized | Whole-AABB Coverage | **Playable-Leaf Coverage (AUD-05)** |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Quake II `base1.bsp` | `IBSP` v38 | `11,434 B` | `73` / `120` | `0` / `0` | `31.4%` (`1285/4096`) | **`100.0%` (`2460/2460`)** |
| Quake 1 `e1m1.bsp` | `BSP29` | `14,426 B` | `42` / `244` | `0` / `0` | `56.0%` (`2292/4096`) | **`100.0%` (`1530/1530`)** |

### 4.2 Level-Load Parallel SFX Preload & EFX State Cache Measurements

- **Level-load SFX preload (`q2re` `map base1`, `183` SFX, Win64 OpenGL, warm OS page cache):**
  - Sequential (`s_asyncSfxPreload 0`): `30 ms`, `32 ms` (mean `31.0 ms`).
  - Parallel `PERF-12` workers (`s_asyncSfxPreload 1`): `15 ms` best, `23 ms` / `29 ms` / `32 ms` across runs (`2.07×` peak speedup on uncompressed stock WAVs; `q1` `e1m1` `107` SFX decoded in `8 ms`).
- **EFX Filter State Caching (`AL_EFX_FILTERS`):**
  - `q2re` `base1` OpenGL: `uploads=74`, `cached_skips=5,490` (**98.7%** upload reduction).
  - `q2re` `base1` Vulkan: `uploads=124`, `cached_skips=9,328` (**98.7%** upload reduction).
  - `q2` Win32 retail `gamex86.dll` `base1`: `uploads=50`, `cached_skips=10,378` (**99.5%** upload reduction).
  - 12-client `q2re` `q2dm1` live bot combat with continuous strafing (`+moveleft`):
    - `s_alOcclusionBudget 0`: `uploads=1,961`, `cached_skips=44,883` (**95.8%** reduction).
    - `s_alOcclusionBudget 6`: `uploads=1,099`, `cached_skips=66,236` (**98.4%** reduction).

### 4.3 Live Windowed Probes & Visual Verification (`+set vid_fullscreen 0`, engine `screenshotpng`)

All runtime probes ran in isolated `.tmp/aud05/` `homedir` paths against read-only local retail installs:

- **Win64 `q2re` OpenGL (`map base1`):** Verified `AL_OUTPUT_LIMITER: enabled`, `AL_SOURCE_RADIUS: enabled`, `AL_REVERB_SLOTS: 2-slot ping-pong crossfade (max_sends=2)`, `AL_AUDIO_ZONES: 73 zones from maps/base1.azb (active=on, zone=bsp_stone-room_045)`, `Available HRTF profiles (1): [0] Built-In HRTF`, `captions/q2re.json` (`14` entries, live `[Explosion]` caption triggered by intro explosion), and `listAssetResidency` (`audio items=183 RAM=8.88 MB budget=64.00 MB evict=0`). Visually verified engine screenshots of:
  1. Modern RmlUi 4-line stacked HUD subtitles with `< [Blaster fire]` / `[Heavy machinery hum] >` directional cues and live `[Explosion]` caption (`136 FPS`),
  2. Modern RmlUi Settings Tab 4 (Audio) displaying `HRTF Profile`, `Output Limiter`, and `Dialogue Ducking`,
  3. Classic `q2pro.menu` Sound Setup (`pushmenu sound`) displaying `HRTF profile`, `output limiter`, `dialogue ducking`, `directional captions`, `music fade time`, and `parallel SFX preload`.
- **Win64 `q2re` Vulkan (`map base1`):** Confirmed pixel-identical Modern RmlUi 4-line stacked directional subtitles (`231 FPS`), `AL_OUTPUT_LIMITER: enabled`, `AL_REVERB_SLOTS: 2-slot ping-pong crossfade`, `AL_EFX_FILTERS: uploads=124, cached_skips=9328`, `base1.azb` active zone `bsp_stone-room_045`, and `listAssetResidency` (`8.88 MB / 64.00 MB`).
- **Win32 x86 retail `q2` OpenGL (`gamex86.dll`, `map base1`):** Verified `captions/q2.json` (`14` entries), `base1.azb` active zone `bsp_stone-room_045`, `AL_EFX_FILTERS: uploads=50, cached_skips=10378`, and 32-bit `listAssetResidency` (`audio items=128 RAM=7.44 MB budget=32.00 MB evict=0`).
- **Win64 retail `q1` OpenGL (`map e1m1`):** Verified `captions/q1.json` (`12` entries), `e1m1.azb` active zone `bsp_stone-room_033`, `8 ms` parallel preload (`107` SFX), `listAssetResidency` (`audio items=107 RAM=1.31 MB budget=64.00 MB`), and visually verified Classic Q1 multi-line directional HUD subtitles above the status bar.
