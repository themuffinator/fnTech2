# fnTech2 Console Variables (CVar) Reference

This reference documents key player-facing console variables introduced or
updated across **fnTech2**, `q2repro` / Rerelease, OpenGL & Vulkan renderers,
OpenAL Soft audio, SDL3 input/gamepad, demo playback, savegames, Quake 1 /
Quake Rerelease, and optional local-IPC presence. Run `cvarprofile` in the
console at any time to inspect the active game profile's default-value
overrides, profile-scoped cvars, default network port, and post-`default.cfg`
sanitization rules.

See also [Getting Started](GETTING_STARTED.md) and the
[Games Guide](GAMES.md).

## Startup, Profile & Filesystem

| CVar | Default | Scope | Description |
| --- | --- | --- | --- |
| `com_gameProfile` | *(auto)* | Startup (immutable) | Explicitly select one startup game profile (`q1`, `q1re`, `qw`, `hexen2`, `hw`, `q2`, `q2-demo`, `q2-test`, `q2re`, `kmq2`, `sin`, `heretic2`, `kingpin`, `daikatana`, `sof`, `anachronox`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`, `ufoai`). |
| `basedir` | `.` | Startup | Read-only game installation root containing `baseq2/`, `id1/`, `rerelease/`, etc. |
| `homedir` | *(OS user dir)* | Startup | Writable root for configs, saves, logs, and demos (`paths` inspects active locations; `openConfigFolder` / `openSavesFolder` / `openCacheFolder` / `openScreenshotsFolder` / `openVideosFolder` open them safely). |
| `fs_cachepath` | *(OS cache dir)* | Startup | Dedicated cache root for shader binaries, Vulkan pipeline caches, `.fnnav` bot navigation caches, and BSP caches (separate from user configs/saves; clearable safely from **Settings → Files & Storage** or `cache_clear`). |
| `fs_screenshotPath` | *(OS Pictures)* | All | Custom folder override for saved screenshots (defaults to `<OS Pictures>/fnTech2/<profile>` in standard desktop installs, or `<homedir>/screenshots` in portable/sandboxed runs). |
| `fs_videoPath` | *(OS Videos)* | All | Custom folder override for captured videos (defaults to `<OS Videos>/fnTech2/<profile>` in standard desktop installs, or `<homedir>/videos` in portable/sandboxed runs). |
| `fs_portable` | `0` | Startup | When `1`, keep writable data, caches, and media beside the executable instead of OS user directories. |
| `game` | *(profile base)* | Runtime | Active mod directory (supports comma/semicolon stacking on `q1`/`q1re`, e.g. `quoth,my_mod`). |
| `cl_language` / `language` | `"english"` | `q1`, `q1re` | Localization language selector (`loc_<lang>.txt` layered over `loc_english.txt` across VFS). |
| `cl_gameIcon` | `0` | All | Window icon source (`0` fnTech2, `1` game remake icon, `2` retail install icon). |

## Renderer, Display & Aspect

| CVar | Default | Scope | Description |
| --- | --- | --- | --- |
| `r_renderer` | `"opengl"` | All | Active renderer backend (`opengl` or `vulkan`). |
| `vid_fullscreen` | `0` | All | `0` windowed, `1` borderless fullscreen, `>=2` exclusive mode index. |
| `vid_display` | `0` | All | Target monitor index (`0` = primary; `vid_displays` lists monitors, DPI scale, OS HDR/SDR white-level info, and policies; `vid_nextDisplay` / `vid_prevDisplay` cycle monitors; `vid_center` centers the active window; unbound `F11` toggles fullscreen alongside `Alt+Enter`). |
| `r_noborder` | `0` | All | Borderless windowed mode (`1` removes frame/title bar; Alt+drag to move across Win32, SDL3, X11 `_NET_WM_MOVERESIZE`, and Wayland; snaps to monitor edges on Win32; synced with `win_noborder`). |
| `r_centerWindow` | `0` | All | Center windowed client area inside target monitor's usable work area (`0` persists exact `+X+Y` window placement in `vid_geometry`; `1` centers accounting for title bar/frame insets). |
| `vid_maximized` | `0` | All | Persist maximized state for normal windowed mode across startup and `vid_restart fast` transitions (`0` normal window, `1` restored maximized). |
| `r_displayRefresh` | `0` | All | Explicit exclusive fullscreen refresh rate override in Hz (`0` keeps mode or desktop refresh rate). |
| `r_inhibitScreenSaver` | `1` | All | Prevent OS screensaver and display sleep while the window is active and focused (`0` disables inhibition; automatically released on blur, minimize, suspend, or shutdown across Win32, SDL3, X11, and Wayland). |
| `r_minimizeOnFocusLoss` | `-1` | All | Exclusive fullscreen focus-loss policy (`-1` auto: minimize on single-monitor setups only and keep visible on multi-monitor setups; `0` never minimize; `1` always minimize). |
| `cl_flashWindow` | `1` | All | Flash the taskbar/dock button (`FlashWindowEx` / `SDL_FlashWindow` / X11 `_NET_WM_STATE_DEMANDS_ATTENTION` / Wayland `xdg_activation_v1`) when map loading finishes while unfocused. |
| `r_vk_present_wait` | `0` | All (Vulkan) | Opt-in low-latency frame pacing via `VK_KHR_present_wait` / `VK_KHR_present_id` when supported by the Vulkan driver (bounded by a 250 ms safety timeout; `gfxinfo` reports support and dynamic `maint1` present-mode switching). |
| `r_vk_exclusive_fullscreen` | `0` | Windows (Vulkan) | Opt-in `VK_EXT_full_screen_exclusive` acquisition in exclusive fullscreen (`0` default keeps modern DXGI flip-model safe; `1` requests full-screen exclusive when supported and recovers cleanly on mode loss; `gfxinfo` reports `fse=<supported>/<active>`). |
| `cl_maxfps_unfocused` | `60` | All | Frame rate cap in Hz while unfocused in-game (`0` disables unfocused cap; menus/disconnected remain capped at 60 FPS; fully occluded unfocused windows automatically throttle to 10 FPS). |
| `r_crop_43` / `r_pillarbox` | `0` | All | Opt-in centered 4:3 pillarbox/letterbox viewport with black bars. |
| `r_pixel_aspect` | `1.0` | All | Opt-in pixel aspect ratio (`0.5`–`2.0`; set `1.2` for authentic DOS 320x200 / 640x400 on 4:3 CRTs). |
| `r_borderless_scale` | `0` | All | Optional borderless fullscreen internal resolution scale (`0` native, `0.25`–`1.0`). |
| `gl_resolution_scale` / `r_resolutionscale` | `1.0` | All | Internal render scale (`0.1`–`2.0` SSAA). |
| `r_resolutionscale_filter` | `0` | All | Upscale filter (`0` linear, `1` crisp nearest-neighbor). |
| `r_anisotropy` / `gl_anisotropy` | `1` | All | Anisotropic texture filtering (`1`, `2`, `4`, `8`, `16`). |
| `gl_multisamples` / `r_multisamples` | `0` | All | MSAA sample count (`0`, `2`, `4`, `8`). |
| `gl_bloom` / `r_bloom` | `1` | All | Post-process bloom glow. |
| `gl_fog` / `r_fog` | `1` | All | Global and height fog rendering. |
| `gl_glowmap_intensity` / `r_glowmap_intensity` | `1.0` | All | Emissive fullbright/glowmap brightness multiplier. |
| `gl_flarespeed` | `8` | Q2/Q2RE | Fade speed for dynamic light flares (`cl_flares` toggles flares). |
| `gl_md5_load` / `gl_md5_use` / `gl_md5_distance` | `1` / `1` / `2048` | Q2RE / Q1RE | Load, toggle, and LOD distance for Nightdive remastered MD5 models (`r_q1_md5` on Q1RE). |
| `gl_damageblend_frac` | `0.2` | All | Intensity multiplier for screen damage tint blends. |
| `r_lighting_mode` | `"classic"` | All | Lighting pipeline (`classic`, `hybrid`, `realtime`, `rt_hybrid`, `rt_full`). `rt_hybrid` (raster primary visibility + raytraced soft sun/RIS shadows, 1-bounce GI/RTAO, and glossy reflections) and `rt_full` (full path tracing with primary rays, multi-bounce GI/reflections, raytraced liquids, and still-camera convergence) require Vulkan (`r_renderer vulkan`); OpenGL logs a one-time warning and falls back to `realtime`. |
| `r_rt_backend` | `0` | Vulkan | Vulkan raytracing backend (`0` auto — prefers hardware `VK_KHR_ray_query`, falls back automatically to compute-shader binned-SAH BVH on non-HW-RT GPUs and Win32 x86; `1` force hardware; `2` force compute SAH BVH). |
| `r_rt_quality` / `r_rt_scale` | `1` / `0` | Vulkan | Raytracing quality preset (`0` low, `1` medium default, `2` high — scales RIS samples, GI/reflection trace range, roughness cutoff, specular bounce depth, and low-tier À-Trous cap) and internal tracing resolution scale (`0` auto: `1.0` on hardware RT, `0.67` on Compute SAH BVH; or manual `0.50`–`1.0` with depth-guided bilateral upscaling and native-resolution viewmodel/sky passthrough). |
| `r_rt_bounces` / `r_rt_reflections` / `r_rt_gi` / `r_rt_gi_strength` | `2` / `1` / `1` / `1.0` | Vulkan | Raytracing max indirect bounces (`0`–`4`, used by `rt_full`), raytraced glossy reflections toggle, raytraced indirect GI/RTAO toggle, and indirect bounce gain (`0.0`–`3.0`). |
| `r_rt_denoise` / `r_rt_denoise_iterations` / `r_rt_accumulate` | `1` / `3` / `1` | Vulkan | Spatiotemporal SVGF denoiser toggle, edge-stopping À-Trous wavelet iterations (`0`–`6`), and unbiased still-camera Monte Carlo accumulation toggle. |
| `r_rt_liquids` / `r_rt_sun_radius` / `r_rt_emissive_scale` / `r_rt_exposure` / `r_rt_hybrid_ambient` | `1` / `1.25` / `1.5` / `1.0` / `0.30` | Vulkan | Raytraced optical liquids in `rt_full` and non-enhanced `rt_hybrid` (Fresnel reflection + Snell/Beer-Lambert refraction), sun disk angular radius in degrees (`0.0`–`8.0`), emissive radiance scale (`0.0`–`6.0`), RT exposure multiplier (`0.1`–`8.0`), and `rt_hybrid` baked lightmap ambient floor (`0.0`–`0.85`). |
| `r_rt_debug` / `r_rt_require` | `0` / `0` | Vulkan | Raytracing diagnostic view (`0` off, `1` direct, `2` indirect GI, `3` specular, `4` normals, `5` albedo, `6` RTAO; `r_rt_report` prints active backend, triangle/light counts, and VRAM) and strict-require toggle (`1` aborts if no RT backend is available). |
| `r_pbr` / `r_parallax` / `r_volumetrics` | `0` | All | Opt-in modern PBR materials, parallax mapping, and volumetric lighting (`r_volumetrics 1` Tier 1 half-res raymarch, `2` Tier 2/3 compute 3D froxels). |
| `r_volumetric_fog_replace` | `0` | All | Optional volumetric replacement mode when `r_volumetrics > 0`: `0` keeps faithful analytical Q1RE/Q2RE global and height fog with layered volumetric light shafts; `1` replaces map global and height fog with calibrated 3D volumetric media (with shadowed god-rays, equilibrium ambient scattering, far-tail continuation, and preserved sky fog). |
| `r_liquid_quality` | `2` | All | Shared OpenGL and Vulkan liquid preset. `0` Classic keeps the original texture warp. `1` Low adds two wave layers, depth-checked refraction, absorption and angle-dependent reflections. `2` Medium adds four wave layers, depth-dependent blur, highlights from scene lights, foam, streaked waterfalls, caustics, bubbling slime and cooling lava. `3` High adds wet banks, displaced waves, planar and screen-space reflections, spray, embers and underwater scattering. It runs two local 128×128 shallow-water grids. `4` Ultra supports four 256×256 grids, more waterfall spray, suspended particles, deferred caustics and a second layer beneath slime. Both tiers sample pool depth, track moving obstacles and simulate currents, eddies, drifting foam, returning droplets and waterfall discharge at 60 ticks per second. Swimmers and plunging water stir a local 3D velocity field that also carries Ultra’s underwater particles. Legacy controls such as `r_liquid_fresnel`, `r_warp_refraction*`, `r_caustics`, `r_reflectivewater`, `r_underwater` and `r_liquidRipples` override preset values until the next quality change. |
| `r_liquidRipples` | `1` | All | Set after selecting High or Ultra. `0` disables the local fluid simulation while retaining the preset's ambient waves and shoreline effects. Classic skips simulation. |
| `r_liquid_flow` | `1` | All | Scales authored current and waterfall forcing from `0` to `2`. At `0` impacts and wading still displace water. This affects presentation only. |
| `r_liquid_lightmaps` | `1` | All | Live toggle for baked & dynamic lighting on water/slime/lava surfaces on lightmapped maps (BSPX/Q2RE/N64/relit; classic Q2 maps with bogus warp lightmap offsets remain safely unlit). |
| `r_underwater_strips` / `r_underwater_magnitude` / `r_underwater_speed` / `r_underwater_spread` / `r_skipUnderWaterFX` | `240` / `6` / `80` / `3` / `0` | All | Tunable underwater fullscreen wave warp parameters (Q2REX-compatible frequency, pixel magnitude, oscillation speed, wave spread, and underwater warp bypass toggle; applies across both OpenGL and Vulkan when `gl_waterwarp` / `vk_waterwarp` is enabled). |
| `r_effects_quality` | `2` | All | Tiered GPU-instanced Enhanced Effects preset shared 1:1 across OpenGL and Vulkan mirroring `r_liquid_quality` (`0` Classic vanilla particles with `0 B` atlas/FX VRAM; `1` Low `1024 px` procedural atlases, BSE mushroom-cloud explosions, 3D weapon/monster muzzle flashes, tracers, blood streams & liquid splashes; `2` Medium default adds depth-validated refractive heat/shockwave distortion, PBR wet-blood oozing/dripping decals, and multi-variant glowing impact marks; `3` High upgrades atlases to `2048 px`, increases pool caps & wave-coupled `liquids.c` ripples; `4` Ultra enables maximum budgets, shadowmap/Sun CSM smoke & explosion occlusion, dynamic GI bounce injection, and full IBL/SSR/rain-diluted PBR blood decals; `fx_stats` / `fx_clear` inspect or clear active pools). Legacy Q2REX cvars (`r_enhanced_effects`, `r_enhanced_effects_gore`, `r_enhanced_effects_gore_lifetime`, `r_enhanced_effects_softness`, `r_enhanced_effects_lighting`, `r_enhanced_effects_physics`, `r_enhanced_effects_density`) remain non-archived compatibility bridges. |
| `r_effects_gore` / `r_effects_gore_lifetime` | `1` / `60` | All | Independent Enhanced Effects gore toggle (`0` suppresses arterial blood streams, ceiling drips, gib trails, and PBR wet-blood decals while keeping non-gore VFX active) and blood decal persistence in seconds (`5`–`600`). |
| `r_decals` / `r_decal_max` / `r_decal_time` | `0` / `512` / `30` | All | BSP-clipped static-world combat impact marks (8 multi-variant kinds: bullet, pellet, flechette, blaster burn, molten rail spatter, explosion, big explosion, BFG scorch) with cooling emissive glow and repeat-hit coalescing (`r_decals 1` enabled in Balanced/Quality/Ultra presets; `0` off in Vanilla/Retro/Competitive). |
| `r_team_weapon_colors` | `0` | All | Optional CTF team-colored tinting for enhanced weapon tracers, railgun spirals, 3D muzzle flashes, and hot impact burns (`0` keeps classic weapon hues). |
| `r_motionBlur` / `r_motionBlurStrength` / `r_motionBlurMax` | `0` / `0.65` / `0.035` | All | Opt-in depth-reprojected camera motion blur (`0` off, `1` low 8-tap, `2` medium 12-tap, `3` high 16-tap), shutter exposure scale (`0.0`–`2.0`), and maximum viewport-fraction velocity cap (`0.005`–`0.08`); excludes first-person viewmodels and HUD/console with instant teleport/cut resets across OpenGL & Vulkan. |
| `r_colorPipeline` / `r_hdrDisplay` / `r_hdrOutputPaperWhite` | `"legacy"` / `0` / `200` | All | Linear HDR color pipeline, OS HDR display output (`0` off, `1` force HDR, `2` auto-follow active monitor OS HDR state via Win32 `DISPLAYCONFIG` / SDL3), and SDR paper-white reference in nits (`0` auto-syncs from OS SDR brightness slider). |
| `r_maxparticles` | `16384` | `q1`, `q1re` | Dynamic on-demand ceiling (`1024`–`65536`) for Quake 1 particle pools. |
| `r_wadtextures` | `1` | `q1`, `q1re` | Resolve external `.wad` archives named by worldspawn `"wad"` (`0` off, `1` fallback when missing, `2` override). |
| `r_retro_software` | `0` | All | Opt-in 1997 software-renderer palette quantization & ordered dithering emulation. |
| `r_retro_software_colormap` | `1` | `q1`, `q1re` | Guide retro software LUT quantization with `gfx/colormap.lmp` shade ramps. |
| `r_retro_software_dither_viewmodel` | `0` | `q1`, `q1re` | Keep viewmodels un-dithered in retro software mode when `0` (matching WinQuake). |
| `r_retro_menu_dim` | `1` | `q1`, `q1re` | Use authentic 8-bit stipple menu dimming when `r_retro_software` is active. |

## Audio (OpenAL Soft, DMA & Music)

| CVar | Default | Scope | Description |
| --- | --- | --- | --- |
| `s_enable` | `2` | All | Sound engine (`0` disabled, `1` software DMA, `2` OpenAL Soft). |
| `s_muteWhenUnfocused` / `s_auto_focus` | `1` / `2` | All | Silence SFX, music, and cinematics when the window loses focus (`s_muteWhenUnfocused 1` / `s_auto_focus 2` enabled by default; `s_auto_focus 1` silences only when minimized; `s_muteWhenUnfocused 0` / `s_auto_focus 0` keeps audio playing in the background). |
| `al_device` | `""` | All | Preferred OpenAL Soft output device name (supports live hotplug and automatic fallback/restore; `al_devices` lists available endpoints). |
| `s_alOutputMode` | `"auto"` | All | OpenAL Soft speaker output layout (`auto`, `headphones`, `speakers`, `quad`, `5.1`, `6.1`, `7.1`). |
| `al_resampler` | `"default"` | All | OpenAL Soft `AL_SOFT_source_resampler` preset (`default`, `point`, `linear`, `cubic`, etc.). |
| `s_dma_resample` | `1` | All | Software DMA mixer upsampling (`0` point-sampled, `1` linear interpolation). |
| `al_hrtf` | `0` | All | Headphone HRTF 3D spatialization (`0` off, `1` auto, `2` force; promoted automatically by `s_alOutputMode headphones` when `>= 1`). |
| `s_alHrtfId` | `""` | All | Named or indexed OpenAL Soft HRTF profile override (`s_alListHrtfs` enumerates installed profiles). |
| `al_reverb` / `al_reverb_lerp_time` | `1` / `0.5` | All | OpenAL EFX environmental reverb and preset crossfade time (seconds). |
| `s_alOcclusion` / `s_alOcclusionStrength` | `1` / `1.0` | All | Ray-traced wall, door, and liquid sound occlusion with surface-escape bias and attenuation strength (`0.0`–`2.0`). |
| `s_alAirAbsorption` | `2.0` | All | Per-source OpenAL EFX high-frequency distance air absorption (`0.0`–`10.0`, scaled via `AL_METERS_PER_UNIT`). |
| `s_alAudioZones` / `s_alReverbGain` | `1` / `1.0` | All | Load compiled `.azb` BSP acoustic zone sidecars (`fntech2-audiozonesc`, `s_alZoneInfo`; falls back to runtime ray probes on custom maps) and scale wet reverb send gain. |
| `s_doppler` / `s_alDopplerFactor` / `s_alDopplerSpeed` | `1` / `1.0` / `13500` | All | OpenAL 3D projectile Doppler pitch shift (`s_doppler_factor` and `s_doppler_speed` remain synced aliases). |
| `s_bsp_soundpos` | `1` | `q2`, `q2-demo` | Use nearest-point AABB brush-model sound origin (`1`) vs classic midpoint (`0`). |
| `s_dialogueVolume` | `1.0` | All | Independent volume multiplier (`0.0`–`2.0`) for spoken dialogue/briefing voice channels (`[VO]`). |
| `s_dialogueDucking` | `0.0` (`0.35` on dialogue titles) | All | Gentle SFX/music ducking while spoken dialogue plays (enabled at `0.35` by default on `kingpin`, `sin`, `heretic2`, `daikatana`, `anachronox`, and `sof`; `0.0` elsewhere). |
| `s_memoryBudgetMB` | `64` (`32` on 32-bit) | All | Aggregate resident audio sample budget in MiB (`0` disables eviction; `listSounds` reports residency and `snd_trim` trims idle samples without cutting active voices). |
| `s_asyncStreamDecode` | `1` | All | Decode soundtrack stream blocks asynchronously on `PERF-12` job workers (3-block lookahead; `0` uses synchronous main-thread decoding). |
| `cl_subtitles` / `cl_subtitles_hold` / `cl_subtitles_scale` | `0` / `1.5` / `1.0` | All | Universal playback-driven closed captions (`0` off, `1` dialogue, `2` dialogue + SFX; loads `captions/<profile>.json` + native *Heretic II* `levelmsg.txt`, with `snd_subtitles_reload` and `subtitle_test`). |
| `al_timescale` | `1` | All | Scale OpenAL pitch with `timescale` during slow-motion / demo playback. |
| `ogg_enable` / `ogg_volume` | `1` / `1` | All | Soundtrack music playback (`.ogg`, `.opus`, `.flac`, `.mp3`, `.wav`, `.mid`/`.midi`, *SoF* `.dms`/`.adp`, *SiN* `.mus`); bridged with legacy `bgmvolume`, `cd_nocd`, `s_musicvolume`, `snd_music_volume`, `cl_ogg_music`, `cl_ogg_volume`. |
| `ogg_ignoretrack0` / `ogg_showtrack` | `0` / `1` | All | Ignore silence track `0` requests and configure the HUD Now Playing toast (`0` off, `1` brief, `2` always). |
| `ogg_menu_track` / `ogg_remap_tracks` | `"77"` / `1` | All | Main-menu music track (`77` selects the profile default automatically for `q2re`, `tfol`, `daikatana`, `anachronox`, etc.) and Quake II mission-pack track remapping (`xatrix`/`rogue`). |
| `bgmtype` / `bgmvolume` | `cd` / `1` | `q1`, `q1re`, `qw`, `hexen2`, `hw` | Music source selection on *Hexen II* / *HexenWorld* (`cd`, `midi`, `none`) and bidirectional legacy volume alias synced with `ogg_volume`. |
| `s_q1_remastered_audio` | `1` | `q1re` | Select 2021 remastered (`1`) vs sibling retail classic `id1` (`0`) WAV sound effects. |

## Client, HUD, Viewmodel & Demos

| CVar | Default | Scope | Description |
| --- | --- | --- | --- |
| `cl_cgame_notify` | `1` | Q2RE | Route cgame notification lines through the client notify overlay. |
| `cl_flares` | `1` | Q2 / Q2RE | Render light sprite flares. |
| `scr_safe_zone` | `0.02` | All | Overscan HUD safe-zone margin fraction (`0.0`–`0.1`). |
| `scr_hud_aspect` | `"auto"` | All | Ultrawide HUD horizontal anchoring (`auto`, `0` full-width screen edges, `1` clamp HUD to centered 16:9, `2` clamp HUD to centered 4:3, `3` explicit `scr_hud_aspect_custom`). |
| `cl_hud_squeezedigits` | `1` | Q2 / Q2RE | Automatically compress 4-digit classic HUD counters (health/armor/ammo `>= 1000`) instead of overflowing into adjacent icons. |
| `cl_gunfov` / `r_gunfov` | `90` (`0` Blendo) | All | Independent viewmodel field of view (`0` matches world FOV; defaults to `0` on `gravitybone`/`tfol`, archived and synchronized across both aliases). |
| `bobskip` | `0` | All | Suppress camera view bobbing for motion-sickness accessibility. |
| `hand` | `2` (`q1`) / `0` (`q2`) | All | Viewmodel alignment (`0` right, `1` left, `2` center). |
| `cl_gunx` / `cl_guny` / `cl_gunz` | `0` | All | Fine local-space viewmodel offset adjustments (archived and exposed in Classic & Modern Gameplay menus). |
| `r_ringalpha` / `cl_bobmodel` | `0` / `0` | `q1`, `q1re` | Optional translucent Ring of Shadows viewmodel (`>0`) and figure-8 weapon bob (`1`). |
| `scr_showfps` / `scr_showframetime` | `0` / `0` | All | Corner FPS counter and frame-time (`ms`) telemetry overlay across OpenGL & Vulkan. |
| `scr_showspeed` / `scr_showtimer` / `scr_showkills` | `0` / `0` / `0` | All | Cross-profile single-player speedrun/HUD telemetry: horizontal speed (`ups`), level timer, and kills/secrets progress (`scr_hud_aspect`-anchored). |
| `scr_showstats` / `scr_showmapname` / `scr_intermission_mapname` | `0` | `q1`, `q1re` | Opt-in kills/secrets/timer HUD, 4s map-entry title banner, and intermission map title. |
| `r_speeds` | `0` | `q1`, `q1re` | Frame timing, world/entity polygon count, and dlight overlay (OpenGL & Vulkan). |
| `crosshair` / `crosshair_image` | `1` (`3` `q2re`, `0` `q2-test`/`anachronox`/`ufoai`) / `""` | All | Built-in or custom PNG/TGA crosshair image (`ch_scale`, `ch_x`, `ch_y`, `ch_health`). |
| `cl_crosshair_vector` | `0` | All | Zero-asset resolution-independent GPU SDF procedural vector crosshair (`0` off, `1` classic cross, `2` dot, `3` circle-dot, `4` T-cross, `5` brackets; tuned with `cl_crosshair_size`, `cl_crosshair_thickness`, `cl_crosshair_gap`, `cl_crosshair_outline`, `cl_crosshair_dot`, `cl_crosshair_color`, `cl_crosshair_alpha`, `cl_crosshair_dynamic`). |
| `r_screenshot_timestamp` | `1` | All | Auto-name `screenshot` captures as `<profile>_<map>_YYYY-MM-DD_HH-MM-SS.<ext>` (`0` keeps classic sequential `quake000.png` naming). |
| `ui_onScreenKeyboard` | `1` | All | Enable the built-in controller-driven RmlUi on-screen keyboard (`0` off, `1` auto on gamepad text entry, `2` always show for text fields and console). |
| `cl_menuBlur` | `1` (`0` Blendo) | All | Soft-focus Gaussian pyramid blur behind retained in-game RmlUi menus (`0` sharp, `0.0`–`1.0` scales blur radius and composite weight together across OpenGL & Vulkan; defaults to `0` on `gravitybone`/`tfol` and suppressed under `ui_opaque_backing 1`, `ui_high_contrast 1`, and `ui_backend classic`). |
| `scr_demobar` / `cl_demo_shortcuts` | `1` / `1` | All | Interactive demo timeline scrubber and unbound keyboard shortcuts (`0`–`9`, `,`/`.`, `Home`/`End`, `[`/`]`, `Space`). |
| `cl_autorecord` / `cl_autorecord_max` | `0` / `0` | All | Opt-in automatic timestamped demo recording (`auto_<map>_YYYYMMDD_HHMMSS`) with optional pruning cap. |
| `ui_mouse` | `1` | All | Toggle mouse hover/click/wheel navigation in classic menus. |
| `cl_q1_default_mod` | `""` | `q1`, `q1re` | Pinned default mod highlighted in the Classic Q1 Mods Browser. |

## Input, Gamepad & Gameplay

| CVar | Default | Scope | Description |
| --- | --- | --- | --- |
| `in_lateLook` | `0` | All | Opt-in presentation-only late-look yaw/pitch interpolation (`0` off by default; never alters simulation `usercmd_t` or network/demo packets). |
| `in_gamepadAutoHandover` | `1` | All | Automatically switch active gamepad ownership to whichever connected controller receives real stick, trigger, or button input (`inputStats` inspects active pad and mouse coalescing). |
| `in_gamepadDisconnectPause` | `1` | All | Automatically pause single-player gameplay when the active gamepad disconnects unexpectedly (multiplayer stays running). |
| `cl_autohop` | `0` | All | Opt-in jump auto-retrigger while holding jump (automatically disabled in competitive MP). |
| `cl_smartjump` | `0` | `q1`, `q1re` | Opt-in full-speed underwater swim-up on jump without vanilla QC clamp (`0` preserves speedrun/demo parity). |
| `joy_aim_assist` / `joy_aim_assist_cone` | `0` / `8.0` | All | Opt-in SP/PvE controller reticle slowdown & active-stick magnetism (auto-disabled in competitive MP). |
| `joy_adaptive_triggers` / `joy_adaptive_triggers_strength` | `0` / `0.7` | All | Opt-in DualSense PS5 adaptive trigger profiles via SDL3 HID effects. |
| `sv_map_fixes` | `1` | All | CRC-verified opt-in entity fixes for known retail map bugs (e.g. Q1 `dm2.bsp` music, `e4m7.bsp` teleporter destination). |
| `sv_autosave_slots` / `sv_q1_autosave_level` / `sv_q1_autosave_interval` | `3` / `1` / `0` | All / `q1` | Rotating grounded autosave slots, level-start autosave trigger, and optional interval (seconds). |
| `cl_save_thumbnails` | `1` | All | Capture optional sidecar `.tga` preview thumbnails alongside saves (without altering retail save formats). |

## Optional Online & Presence

| CVar | Default | Scope | Description |
| --- | --- | --- | --- |
| `rcon_password` / `sv_password` / `password` | `""` | All | Server remote-console password and optional connect password (NetQuake/DarkPlaces OOB `rcon` on `q1`/`q1re`). |
| `cl_discord_rpc` | `0` | All | Opt-in cleanroom local-IPC Discord Rich Presence (`0` dormant; fails silently when Discord is not running). |
| `cl_discord_rpc_client_id` | `""` | All | Optional custom Discord Application ID for local-IPC Rich Presence. |

## Competitive Multiplayer (`Q2MP-02`–`Q2MP-06`)

| CVar | Default | Scope | Description |
| --- | --- | --- | --- |
| `sv_comp_ruleset` / `sv_comp_flags` | `"open"` / `"0x3ff"` | Q2 / Q2RE server | Server-authoritative competitive visibility & presentation policy (`open`, `standard`, `strict`, `custom`). Advertises `crule` in serverinfo and connect handshake only when non-`open`; `comp_policy` inspects active client policy. |
| `r_drawflat` / `r_wallcolor` / `r_floorcolor` | `0` / `"0.55 0.58 0.62"` / `"0.35 0.37 0.40"` | All (GL + Vulkan) | Flat solid-color world surface mode (`0` off, `1` walls+floors, `2` walls only, `3` floors only), respecting `sv_comp_ruleset`. |
| `r_brightskins` / `cl_brightskin_enemy_color` / `cl_brightskin_team_color` | `0` / `"lime"` / `"cyan"` | Q2 / Q2RE (GL + Vulkan) | Fullbright high-contrast player coloring (`0` off, `1` all players, `2` enemies only), respecting `sv_comp_ruleset`. |
| `cl_enemymodel` / `cl_enemyskin` / `cl_teammodel` / `cl_teamskin` | `""` | Q2 / Q2RE | Client-side forced enemy/teammate player model and skin overrides with model-based TDM detection (`DF_MODELTEAMS` / OpenTDM). |
| `gl_doublelight_entities` / `vk_doublelight_entities` | `0` | All (GL + Vulkan) | Q2PRO-style 2× entity lighting modulation, bidirectionally synchronized across OpenGL and Vulkan. |
| `gl_vertexlight` / `vk_vertexlight` / `gl_invert` / `vk_invert` | `0` | All (GL + Vulkan) | Synchronized OpenGL & Vulkan vertex lighting and wall-texture inversion parity. |
| `r_vk_low_latency` | `0` | Vulkan | Cap Vulkan swapchain queue depth to 1 in-flight GPU frame for minimum display latency (`1` in Competitive preset). |
| `cl_weapon_bar` (`cl_weaponBar`) / `cl_weapon_bar_full` / `cl_weapon_bar_low_ammo` | `5` / `0` / `2` | Q2 / Q2RE | Quake Live-style icon weapon bar (`0` off, `1` left vertical, `2` right vertical, `3` bottom horizontal, `4` timed Q3, `5` timed Q2R carousel), full unowned-dimmed roster toggle (`cl_weapon_bar_full`), and empty/low ammo coloring (`cl_weapon_bar_low_ammo`). |
| `scr_killfeed` / `scr_caster_hud` | `0` | Q2 / Q2RE | Structured top-right killfeed and spectator/demo caster roster (team stripes, active weapon, live frags/deaths, powerups, and watched POV HP/Armor/Ammo). |
| `scr_damage_done` / `scr_match_stats` / `scr_net_telemetry` | `0` | Q2 / Q2RE | Crosshair damage feedback (`1` stacked burst, `2` floating popups), compact live Damage/K-D/Streak strip (`comp_stats`), and color-coded Ping/Jitter/Loss/Tickrate badge. |
| `scr_strafe_hud` / `scr_showkeys` | `0` | Q2 / Q2RE | Speedometer, pre-speed, peak speed, CGaz acceleration bar (`1` speed, `2` + CGaz, `3` + Q2 45° snapzones), and pressed movement-key overlay. |
| `cl_hitsound` / `cl_hitsound_volume` / `cl_hitsound_min_pitch` / `cl_hitsound_max_pitch` / `cl_killsound` | `0` / `1.0` / `0.65` / `1.35` / `0` | Q2 / Q2RE | Damage-scaled hitsounds (`1` flat, `2` pitch-scaled by damage dealt) and kill confirmation chime with zero-asset procedural PCM fallback. |
| `cl_zoomfov` / `cl_zoomsens` / `cl_zoomtime` | `45` / `0` / `0.08` | Q2 / Q2RE | Native smooth `+zoom`/`-zoom`/`zoomtoggle` FOV and sensitivity scaling (`0` auto-scales by `tan(zoom/2)/tan(base/2)`). |
| `cl_fps_preset` | `0` | Q2 / Q2RE | Competitive Q2 physics frame-rate preset selector (`125`, `250`, `333`, `500`, `0` custom; pairs with persisted `weapcfg` per-weapon `fov`/`sens`/`crosshair`/`chcolor`/`chsize`/`gun`/`alpha` overrides). |
| `s_volume_weapons` / `s_volume_footsteps` / `s_volume_items` / `s_volume_chat` / `s_volume_hitsound` | `1.0` | All | Independent competitive audio category volume multipliers (`0.0`–`2.0`; `1.0` preserves vanilla mix). |
| `s_mumble_link` | `0` | All | Opt-in clean-room Mumble Link v2 positional audio shared-memory export (`MumbleLink`). |
| `cl_team_macros` | `0` | Q2 / Q2RE | Opt-in `%h`/`%a`/`%w`/`%l`/`%t`/`%p` teamplay macro expansion on outgoing `say_team` messages (pairs with `$cl_streak`, `$cl_dmg`, `$cl_ruleset`, `$loc_here`). |
| `cl_connect_queue` | `0` | Q2 / Q2RE | Automatic retry queue when joining a full server (`connect_queue <addr>` / `connect_queue stop`; pairs with `servers_find_player` and `quake2://` URI handling). |
| `cl_autorecord_format` / `cl_autoscreenshot` / `cl_demo_autobookmark` | `"auto_{map}_{date}_{time}"` / `0` / `0` | Q2 / Q2RE | Templated demo auto-recording (`{date}`/`{time}`/`{map}`/`{server}`/`{pov}`/`{mod}` and `%Y%m%d`/`%map`), intermission auto-screenshot, persistent `.bm` timeline bookmarks (`demo_bookmark`/`_next`/`_prev`/`_list`/`_clear`), highlight auto-bookmarking, and `demo_freecam`. |
| `cl_practice_item_timers` | `0` | Offline / Spec / Demo only | Local item respawn countdown HUD (`practice_start <map>`); strictly disabled on live remote multiplayer servers. |
| `sv_antilag` / `sv_antilag_maxms` / `sv_antilag_nudge` / `sv_antilag_debug` / `cl_antilag` | `0` / `200` / `0` / `0` / `1` | Q2 / Q2RE | Opt-in clean-room server-side lag compensation with bounded 32-frame circular hitbox history, `[AL]` serverinfo advertisement when enabled, per-client `cl_antilag 0` opt-out, and `sv_antilag_status` / `sv_comp_status`. |
