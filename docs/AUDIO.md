# Audio, Spatial Acoustics, and Subtitles

fnTech2 ships with **OpenAL Soft** spatial audio by default and keeps a
**Software DMA** fallback for older hardware or purist setups. Audio settings
are available in **Settings → Sound** (Classic and Modern RmlUi menus) and via
the [Console](CONSOLE.md).

## Sound engines and live device hotplug

| Setting | Default | What it does |
| --- | --- | --- |
| `s_enable` | `2` | `0` disabled, `1` Software DMA mixer, `2` OpenAL Soft 3D spatial audio |
| `al_device` | `""` | Preferred output device name (`al_devices` lists every detected endpoint) |
| `s_volume` | `0.7` | Master sound-effects volume |
| `s_dialogueVolume` | `1.0` | Independent volume multiplier (`0.0`–`2.0`) for spoken dialogue and briefings |

When you unplug USB headphones, switch Bluetooth audio, or wake an HDMI monitor
on Windows (WASAPI) or Linux (PulseAudio/PipeWire), fnTech2 automatically
reopens OpenAL Soft on the fallback device without interrupting gameplay, and
automatically restores your preferred `al_device` when you plug it back in.

## Speakers, headphones, and HRTF

For true 3D front/back/above/below localization on headphones:

```cfg
s_alOutputMode headphones
al_hrtf 1
```

- `s_alOutputMode` supports `auto`, `headphones`, `speakers`, `quad`, `5.1`,
  `6.1`, and `7.1`.
- `al_hrtf` accepts `0` (off), `1` (auto on headphones), and `2` (always on).
- Run `s_alListHrtfs` to see installed OpenAL Soft HRTF profiles and set
  `s_alHrtfId` if you want to pick a specific profile.
- Menu clicks, HUD alerts, and chat notifications stay on a dedicated dry bus so
  they never sound muddy or underwater.

## Environmental reverb, occlusion, and acoustic zones

fnTech2 combines room reverb with ray-traced acoustics so gunshots, footsteps,
and explosions respond naturally to the room you are standing in:

| Setting | Default | What it does |
| --- | --- | --- |
| `al_reverb` | `1` | OpenAL EFX environmental reverb (per-map `.environments` and smooth crossfading via `al_reverb_lerp_time`) |
| `s_alAudioZones` | `1` | Uses precompiled `.azb` BSP acoustic zones (loaded from user folders or the engine sidecar package) with automatic runtime ray-probe fallback on custom maps (`s_alZoneInfo` inspects the active zone) |
| `s_alOcclusion` | `1` | Smoothly muffles sounds behind solid walls, closed doors, floors, water, and lava (`s_alOcclusionStrength` scales intensity) |
| `s_alAirAbsorption` | `2.0` | Softens high frequencies naturally over long distances |
| `s_doppler` | `1` | Pitch-shifts fast projectiles like rockets and grenades (`s_alDopplerFactor`, `s_alDopplerSpeed`) |

> [!TIP]
> Prefer completely dry classic 1997 audio? Switch to `preset vanilla` or set
> `al_reverb 0`, `s_alOcclusion 0`, `s_alAirAbsorption 0`, and `s_doppler 0`.

## Soundtrack music and streaming

fnTech2 plays external soundtracks in `.ogg`, `.opus`, `.flac`, `.mp3`, and
`.wav` formats without requiring a CD-ROM drive:

- `ogg_enable 1` and `ogg_volume 0.7` toggle and scale soundtrack playback.
- `ogg_showtrack 1` displays a brief **Now Playing** HUD notice when tracks
  change (`0` off, `2` always visible).
- `s_asyncStreamDecode 1` decodes soundtrack blocks on background worker threads
  so large FLAC/Ogg files never hitch frame pacing.
- On `q1re` (Quake Rerelease), `s_q1_remastered_audio 1` chooses the 2021
  remastered WAV sound effects while `0` uses classic sibling `id1` sounds.

## Audio memory budgets

On 32-bit systems or large mega-mods with thousands of custom samples, fnTech2
manages resident audio memory automatically:

- `s_memoryBudgetMB` sets the resident sample cache budget (defaults to `64` MiB
  on 64-bit builds and `32` MiB on 32-bit builds; `0` disables eviction).
- Run `listSounds` to inspect loaded audio residency and `snd_trim` to evict
  idle samples without interrupting currently playing sounds.

## Subtitles and closed captions

fnTech2 includes universal playback-driven subtitles across both Classic and
Modern RmlUi HUDs:

```cfg
cl_subtitles 1
```

- `0` — off.
- `1` — dialogue and briefing captions.
- `2` — dialogue plus important sound-effect cues (`[Secret area discovered]`,
  `[Quad Damage activated]`, door/item cues).
- Adjust hold duration with `cl_subtitles_hold` and text scale with
  `cl_subtitles_scale`.
- Built-in engine caption packs load from `fntech2-pkg.fnz`; custom packs in
  `captions/<profile>.json` override them automatically. *Heretic II* also
  indexes native `levelmsg.txt` voice lines directly. Run `subtitle_test` to
  preview the caption overlay or `snd_subtitles_reload` after editing a pack.
