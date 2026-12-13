# Yamagi Quake II and KMQuake2 UX Scrutiny and Ideal Revisions

> **Development status:** Static source and UX audit at commit `0a71b7670302259bfb6af6a8ffa13f53b4c91156` (`0.1.0` development). Evaluates **pure player-facing user experience** assuming equal release availability, packaging, and maturity — identifying every genuine reason a Quake II player would still choose **Yamagi Quake II** or **KMQuake2** over **fnTech2**, designing the most ideal modern revision of each capability, and promoting all findings into the [fnTech2 development roadmap](ROADMAP.md).

## 1. Purpose, premise, and method

- **Premise:** Assume fnTech2 has already shipped clean cross-platform releases, installers, and closed its 1.0 compatibility gates. Purely from an everyday **user experience** perspective, why would a singleplayer purist, Steam Deck / controller player, low-spec/retro enthusiast, mod player, or classic eye-candy fan still choose **Yamagi Quake II (`yquake2` 8.x)** or **KMQuake2 (`0.20`/`0.21` + Lazarus)** over fnTech2?
- **Method:** Cross-referenced current `yquake2` (through 8.60+) and `KMQuake2` (through 0.20/0.21 + Lazarus) player-facing capabilities directly against committed fnTech2 source files (`src/client/`, `src/server/`, `src/common/`, `src/refresh/`, `src/rend_vk/`, `src/launcher/`, `src/windows/`, `src/unix/video/`) and existing open roadmap items.
- **Provenance & licensing:** Both [Yamagi Quake II](https://github.com/yquake2/yquake2) and [KMQuake2](https://github.com/Knightmare66/kmquake2) are `GPL-2.0-or-later` public open-source projects. This record uses them strictly as **UX and architectural comparison references** (zero source code copied). Every revised design honors all thirteen architecture invariants in [`AGENTS.md`](../../AGENTS.md): immutable profile isolation, strictly engine-only `GPL-2.0-or-later` packaging, dual OpenGL/Vulkan parity, portability across hardware tiers, and opt-in modern features with exact purist rollbacks.

## 2. Where fnTech2 already equals or surpasses both ports

To avoid duplicating existing work, we verified these capabilities directly in fnTech2 source before identifying true gaps:

- **Dual modern renderers with live switching:** OpenGL + native Vulkan (`r_renderer`) with GPU-resident shadowmapping, `16×8×24` compute clustered dynamic lighting, progressive dual-filter bloom, HDR tone mapping (`ACES`/`AgX`/`PBR Neutral`/`Reinhard`), optical bokeh DOF, CRT filter, cel-shading (`gl_celshading`/`vk_celshading`), MD2/MD3/MD5/SKM models, and live GL ↔ VK switching (`src/refresh/`, `src/rend_vk/`).
- **Audio & cinematic breadth:** FFmpeg-backed music streaming across `.flac`, `.opus`, `.ogg`, `.mp3`, and `.wav` (`src/client/sound/ogg.c:66-72`), cinematics across `.ogv`, `.mkv`, `.mp4`, `.roq`, and `.cin` (`src/client/cin.c:91-97`), OpenAL Soft EFX per-map `.environments` reverb, underwater low-pass filtering (`s_underwater`), and `al_merge_looping`.
- **High-refresh pacing & multiplayer:** Sub-millisecond hybrid frame pacing (`CORE-02`), adaptive vsync, multi-master filtered Server Browser, interactive `.dm2`/`.mvd2` demo scrubbing, GTV relay, runtime Recast/Detour bots, Hor+/Vert+ aspect scaling (`inc/common/aspect.h`), unified multi-arch Windows launcher (`UXLN-03`), vanilla-to-modern presets (`UXLN-04`), and optional RmlUi 6.3 modern UI (`UXLN-05`–`UXLN-07`).
- **Multi-game unification:** Eleven profiles (`q1`, `q1re`, `q2`, `q2-demo`, `q2-test`, `q2re`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`) in one engine distribution.

## 3. Scrutiny of Yamagi Quake II: why a user would choose it over fnTech2

### Shortfall Y1 — Best-in-class controller aiming: native Gyro, Flick Stick, and gameplay-driven Haptics

- **Why users choose Yamagi:** Yamagi 8.30–8.60+ is widely regarded as the benchmark for classic FPS controller UX on PC, PlayStation DualSense/DS4, Nintendo Switch Pro, and Steam Deck: native SDL gyroscope aiming with in-menu calibration, Flick Stick, outer-rim stick acceleration, controller picker, and **sound-synchronized haptic rumble with gyro-active dampening** so vibration never shakes motion aim.
- **Verified fnTech2 shortfall:** `src/client/gamepad.c` only exposes basic dual-stick deadzones, scalar power curve (`joy_response_curve`), yaw/pitch speeds, and `IN_Gamepad_Rumble()` — which is **only ever called by the `joy_rumble_test` console command** (`src/client/gamepad.c:99-101`), never by weapon fire, explosions, or player damage. There is zero gyroscope support (`SDL_SENSOR_GYRO`), zero Flick Stick, zero stick layout presets, and zero calibration UI. Furthermore, `src/client/ui_rmlui/rml_runtime.cpp:221` binds `"in_gamepad_rumble"` instead of `"joy_rumble"`.
- **Ideal fnTech2 revision (`INP-02`):** Build a cross-profile **Unified Motion Aiming & Haptics Suite** on SDL3 that surpasses Yamagi:
  - **Gravity-aligned player-space gyro** fusing `SDL_SENSOR_GYRO` + `SDL_SENSOR_ACCEL` (correct yaw regardless of controller/handheld tilt angle), expressed in resolution/FOV-independent **Real-World Scale (RWS)** degrees (`2.0×` = 1° real turn rotates 2° in-game), automatic stationary drift calibration + one-click in-menu calibration with live drift meter, and flexible activation (*Always On*, *Hold to Enable*, *Hold to Disable / Ratchet*, *Auto-Suppress in Menus/Wheels*).
  - **Native Flick Stick** right-stick mode with smooth configurable snap duration and automatic gyro pairing.
  - **Adaptive stick ergonomics:** Separate radial/axial inner & outer deadzones, outer-edge turn-boost ramp (precision inner zone + fast 180° outer rim), one-click presets (*Modern*, *Southpaw*, *Legacy*, *Flick Stick*), and live stick/gyro visualizer in Settings.
  - **Event + audio-envelope haptics:** Dual-motor + SDL3 impulse-trigger rumble driven by client combat events (muzzle flashes, directional damage, explosions, landings) with an automatic low-frequency audio-envelope fallback so third-party mods get tactile rumble automatically, paired with **automatic gyro-active rumble dampening**.

### Shortfall Y2 — 1997 Software Renderer aesthetic (`ref_soft`), `gl_zfix`, and embedded OpenGL ES 3.0 reach

- **Why users choose Yamagi:** A passionate segment of purists plays Yamagi specifically for `ref_soft` (modernized widescreen software renderer with authentic 256-color colormap shading, atmospheric banded light falloff, crisp pixelation, optional `sw_colorlight`, and zero GPU requirement) and `ref_gles3` (Raspberry Pi / ARM SBCs / weak integrated GPUs). Yamagi also eliminates classic Q2 brush flickering via `gl_zfix` and exposes `gl_znear` safely for viewmodel clip tuning.
- **Verified fnTech2 shortfall:**
  - `r_dither` and `r_scale` exist **only** in `src/q1/q1_cl_main.c:2467-2468` and are not wired into Quake II's OpenGL or Vulkan pipelines. fnTech2's *Vanilla / Purist* preset (`src/client/presets.c:87-106`) recreates *GLQuake2*, not *Software Quake II*.
  - Neither OpenGL nor Vulkan implements `gl_zfix` coplanar-surface Z-fighting mitigation, and `gl_znear` is locked behind `CVAR_CHEAT` (`src/refresh/main.c:2878`, `src/rend_vk/vk_main.c:5799`).
  - `gl_bilerp_pics` / `gl_bilerp_chars` unfiltered 2D controls are not surfaced in Settings or guaranteed in Vulkan parity.
  - `gl_profile es3.0` (`src/refresh/main.c:3461-3477`) and CPU software-GL drivers (`llvmpipe` / Windows WARP) are untested and unqualified.
- **Ideal fnTech2 revision (`REND-07`):** Deliver **both** superior 1997 software authenticity and ultra-low-spec reach without maintaining a brittle 4th CPU rasterizer that breaks MD5/Q1/BSPX/RmlUi parity:
  - **Cross-profile "Software (1997)" GPU pipeline & preset (OpenGL & Vulkan at 144–360+ FPS):** Shared colormap quantization + ordered Bayer/blue-noise dithering (`r_dither`) driven by the active game's exact `colormap.pcx`/`palette.lmp` (with optional `sw_colorlight`-style colored lightmap preservation), nearest-sampled lightmaps (`r_lightmap_nearest`), virtual low-res integer pixel scaling (`r_scale`, e.g., 320p/480p/720p nearest upscale with optional crisp native-res HUD/text), crisp square particles on both GL & VK, and unfiltered 2D UI toggle.
  - **Geometry cleanliness:** `gl_zfix` coplanar-brush Z-fighting mitigation across OpenGL & Vulkan (opt-in/default-safe) and non-cheat safely clamped `gl_znear` (`0.5..8.0`) for viewmodel clipping control.
  - **Low-spec & SBC qualification:** First-class OpenGL ES 3.0 (`gl_profile es3.0`) shader qualification on Raspberry Pi / ARM SBC / Mesa EGL plus CPU software-GL (`llvmpipe` / WARP) bootability verification.

### Shortfall Y3 — Everyday Singleplayer QoL: `cl_loadpaused`, Rotating Quicksaves, Borderless + Multi-Monitor, and Classic Map Entity Fixes

- **Why users choose Yamagi:** Yamagi feels effortless for singleplayer campaigns:
  - **`cl_loadpaused`** pauses the game during/after loading a savegame so enemies never shoot you before you regain control.
  - **Borderless windowed fullscreen** and **monitor selection (`vid_displayindex`)** work smoothly without flickering multi-monitor desktops.
  - **Built-in entity fixes (`maps/*.ent`)** silently repair infamous 1997 retail map softlocks and broken secrets (`hangar1`, `jail2`, `jail4`, `mine1`, `mine2`, mission packs).
  - **Quick-save / Quick-load** and clean save management just work.
- **Verified fnTech2 shortfall:**
  - Zero `cl_loadpaused` support (`cl_autopause` in `src/client/main.c:3350` only pauses when console/menu is open).
  - Zero `quicksave`/`quickload` commands, zero `F6`/`F9` defaults, zero rotating quicksave/autosave ring (`src/server/save.c:1034` hardcodes `autosave` to `save1`), and `rml_runtime.cpp:1158` saves to `"quick"` which doesn't even appear in classic `q2pro.menu`'s `save0`..`save15` slots.
  - `src/windows/client.c:332` uses legacy exclusive `ChangeDisplaySettings(..., CDS_FULLSCREEN)` with no borderless windowed fullscreen option; neither Win32 nor SDL3 (`src/unix/video/sdl.c`) exposes a **monitor / display selector (`vid_display`)** in Settings.
  - `src/common/cmodel.c:1200` leaves `map_override_path` empty (`""`) by default and ships zero opt-in CRC-matched classic map bugfix `.ent` patches.
- **Ideal fnTech2 revision (`CORE-03`):**
  - **Modern Display & Windowing:** Unified `vid_fullscreen` modes (**Windowed** / **Borderless Fullscreen** / **Exclusive Fullscreen**) + **Monitor / Display Picker (`vid_display`)** across SDL3, Win32, X11, and Wayland, plus explicit `cl_pause_on_unfocus` / minimize handling.
  - **Bulletproof Save UX:** First-class `quicksave` / `quickload` (`F6`/`F9` default binds), configurable rotating rings (`sv_quicksave_slots`, `sv_autosave_slots`, default 3–5 slots so a bad F6 never softlocks a run), atomic write-and-rename preventing corrupt saves on crash, in-menu delete/rename with overwrite confirmation, non-blocking directory scans, and unified `quick`/`auto` visibility across both classic and modern UIs.
  - **`cl_loadpaused` (`0` off, `1` pause during load, `2` pause until keypress with prompt)** across `q2`, `q2re`, `q1`, and standalone profiles.
  - **Opt-in CRC-verified Classic Map Entity Fix Layer (`sv_map_fixes`):** Non-destructive, engine-owned `.ent` patch files matched strictly by BSP entity-string CRC (`maps/<map>@<crc>.ent`) repairing documented retail `q2`/`xatrix`/`rogue` softlocks and broken secrets without altering retail `.pak` files (`0` restores exact 1997 bugs for purists/speedrunners/strict interop).
  - **Per-Mod Config Isolation:** Clean mod-scoped config overlays so switching mods never clobbers base-game binds or HUD settings.

### Shortfall Y4 — Audio UX Polish: Live Hotplug Recovery, In-Menu Device & HRTF Selection, and Spatial Polish

- **Why users choose Yamagi:** Switching headphones/Bluetooth devices works seamlessly, audio backend and output device selection live right in the Options menu, HRTF and underwater filtering are first-class controls, and `s_bsp_soundpos` fixes brush-entity looping sounds cleanly.
- **Verified fnTech2 shortfall:**
  - `src/client/sound/qal.c:203-204` registers `al_device` and `al_hrtf`, **but neither is exposed in `q2pro.menu` (`src/client/ui/q2pro.menu:138-149`) or RmlUi Settings (`src/client/ui_rmlui/rml_runtime.cpp:202-215`)** — users must discover `al_device ?` in the console.
  - `src/client/sound/qal.c` does **not** load `alcReopenDeviceSOFT`, `ALC_SOFT_system_events`, or `ALC_EXT_disconnect`, so unplugging USB/Bluetooth headphones mid-session kills sound until manual `snd_restart`.
  - Classic `q2` (`!cl.csr.extended`) uses bounding-box centers in `CL_GetEntitySoundOrigin` (`src/client/entities.c:2074-2081`) rather than nearest-point AABB distance on large brush machinery/doors, and `ogg_ignoretrack0` / Now-Playing track controls are absent.
- **Ideal fnTech2 revision (`AUD-02`):**
  - **Seamless Live Device Hotplug:** Integrate `ALC_SOFT_system_events` / `ALC_EXT_disconnect` + `alcReopenDeviceSOFT` so plugging/unplugging headphones or changing the OS default audio device transitions cleanly with zero dropout or manual restart.
  - **Complete Audio UI:** Expose live **Audio Output Device** picker (default + enumerated OS devices), **HRTF** (*Off* / *Auto* / *Force Headphones*), **Sound Backend** (*OpenAL Soft* / *Software DMA*), **EFX Reverb**, **Underwater Filter**, **Doppler**, and optional **Nearest-Point BSP Sound Origin (`s_bsp_soundpos`)** for classic `q2` in both classic and modern UIs.
  - **Soundtrack Polish:** Add `ogg_ignoretrack0`, pause-on-unfocus alignment (`s_auto_focus`), and an optional track switcher / "Now Playing" HUD toast across OGG/FLAC/MP3/Opus/WAV.

### Shortfall Y5 — Native 64-bit / POSIX "Just Works" Friction for Classic `q2`

- **Why users choose Yamagi:** On Linux, macOS, Steam Deck, ARM64, and Windows x64, Yamagi bundles 64-bit GPL `game.so`/`game.dll` modules for `baseq2`, `xatrix`, `rogue`, and `ctf`, so a user who copies `pak0.pak` plays immediately without hunting for modules.
- **Verified fnTech2 shortfall:** fnTech2 strictly honors `AGENTS.md` invariant 8 (engine-only packages, never bundling retail DLLs or game data). While Windows x64+x86 is solved transparently by `UXLN-03` dual-arch dispatch, Linux / macOS / ARM64 / Steam Deck users without an existing `yamagi-quake2` install still face a cold module-missing barrier if they don't manually build `-Dbuild-game=true`.
- **Ideal fnTech2 revision (in `UXLN-08`, coordinated with `PLAT-02`):** Keep core fnTech2 release archives **strictly engine-only**, and add a **Guided Companion GPL Game-Module Manager** in `fntech2-launcher` (plus clear in-engine diagnostics) that detects missing native POSIX/64-bit GPL modules, automatically discovers system/Yamagi/Steam/user modules, lets users point to or manage optional separate GPL companion packs (`baseq2`, `xatrix`, `rogue`, `ctf`, `q2re`), and cleanly lets Windows users switch per-card between **Retail Original `gamex86.dll`** and **64-bit GPL Companion Module** with isolated save folders.

---

## 4. Scrutiny of KMQuake2: why a user would choose it over fnTech2

### Shortfall K1 — General KMQuake2 & Lazarus Campaign / Mod Ecosystem (*The Citadel*, *Lazarus*, etc.)

- **Why users choose KMQuake2:** KMQuake2 + Lazarus (`kmq2gamex86.dll` / `kmq2gamex64.dll` / `kmq2game.so`) is the **only** way to play a massive tier of beloved Quake II singleplayer campaigns and total conversions (*The Citadel*, *Lazarus: Hearts of Iron*, *Dawn of Darkness*, *Awakening*, *Operation Overlord*, *Return to the Dark Zone*, *3-Team CTF*, and hundreds of Lazarus maps).
- **Verified fnTech2 shortfall:**
  - `src/server/game.c:1163-1165` hard-locks `kmq2_proxy` exclusively to `FNTECH2_PROFILE_GRAVITYBONE` and `FNTECH2_PROFILE_TFOL`. General KMQuake2/Lazarus mods cannot load or run at all.
  - `src/common/game_profile.cpp:60` restricts classic `q2` to `FNTECH2_ARCHIVE_PAK | FNTECH2_ARCHIVE_PKZ`, ignoring `.pk3` archives used widely by KMQuake2 mods and HD packs.
  - `inc/common/kmq2_script.h` only parses model skin scripts for Blendo, lacking KMQuake2's full **world surface `.script` shaders** (`animmap`, `scroll`, `turb`/`warp`, `envmap`, `glow`, `detail`, alpha-test cutouts, lightmapped translucent glass).
  - No support for KMQuake2 `.savz` zlib-compressed savegames or Quake 3-style `scripts/*.arena` map metadata + levelshot previews.
- **Ideal fnTech2 revision (`Q2CL-03`):**
  - Register a clean-room, isolated **`kmq2` (KMQuake2 / Lazarus) startup profile** (strictly isolated from `q2` and `q2re` ABI/protocol contracts per `AGENTS.md` invariants 1–5) plus automatic launcher detection for KMQuake2/Lazarus installations and mod packs.
  - Generalize `src/server/kmq2_proxy/` cleanly to support standard **KMQuake2 0.20–0.21 / Lazarus** 32-bit and 64-bit modules (`kmq2gamex86.dll`, `kmq2gamex64.dll`, `kmq2game*.so`/`.dylib`), extended limits (`8192` edicts/models/sounds/images, `+/-32768` coords), KMQuake2 custom temp entities / `svc_fog` / `svc_sky` / server-controlled loop attenuation, `.pk3` mounting, and `.savz` zlib savegame read/write.
  - Generalize `kmq2_script` into a shared **OpenGL & Vulkan World + Model Material Script System** (supporting `animmap`, `scroll`, `turb`, `envmap`, `glow`, `detail`, alpha-test cutouts, and lightmapped translucent surfaces).
  - Parse `scripts/*.arena` and `levelshots/<map>.{png,jpg,tga,pcx}` across both Map Browser and Start Server (benefiting `q2`, `kmq2`, `q2re`, and standalone profiles alike), and support opt-in community `.pk3` packs cleanly without disturbing retail `q2` archive precedence.

### Shortfall K2 — Visceral Combat Feedback & Classic-Friendly Eye Candy (World Decals, Enhanced Particles, Underwater Caustics, Reflective Water/Mirrors, Classic Dynamic Shadows)

- **Why users choose KMQuake2:** Compared to vanilla Q2, KMQuake2's combat feels dramatically punchier and worlds feel richer: clipped bullet holes, scorch marks, and blood splatters stay on walls after firefights; sparks, smoke, embers, and underwater bubbles replace flat pixel dots; sunlit caustics shimmer underwater; `func_reflect` mirrors and reflective water add depth; and stencil shadow volumes cast real shadows even in 1997 classic maps that lack `q2re` `CS_SHADOWLIGHTS`.
- **Verified fnTech2 shortfall:**
  - **Zero persistent world decals (`r_decals`)** on OpenGL or Vulkan.
  - **Zero enhanced textured particle tier** (`gl_partstyle` in `src/refresh/tess.c:117` only flips `BLEND` vs `ADD` on untextured dots/quads).
  - **Zero underwater caustics (`r_caustics`)** on OpenGL or Vulkan.
  - **Zero planar reflection / mirror support** (`func_reflect` / `r_reflectivewater`).
  - Classic `q2` maps without `CS_SHADOWLIGHTS` only get legacy planar blob shadows (`gl_shadows 2`) rather than modern dynamic-light shadow casting.
- **Ideal fnTech2 revision (`REND-06`):** Build a clean-room, strictly **opt-in** Atmospheric & Combat FX Suite with full OpenGL & Vulkan parity and **zero overhead when disabled** (off in *Vanilla* / *Competitive*, on in *Balanced* / *Quality* / *Ultra*):
  - **Lit BSP-Clipped World Decals (`r_decals`, `r_decal_max`, `r_decal_time`):** Polygon-clipped strictly to BSP brush faces (zero corner overhang), hardware depth-bias (zero Z-fighting), and **shaded by the surface's lightmap, clustered dynamic lights, and shadowmaps** (strictly superior to KMQuake2's unlit GL1 decals!), backed by a bounded ring buffer with zero-asset procedural textures (bullet holes, blast scorch marks, plasma/blaster burns, rail scars, blood splatters) — reusable across `q2`, `kmq2`, `q2re`, and `q1`.
  - **Tiered Procedural GPU Particle FX (`r_particles_style`: `classic` | `soft` | `enhanced`):** Zero-retail-asset procedural atlas supporting authentic 1997 squares (`classic`), soft anti-aliased dots (`soft`), and smoke plumes, directional velocity-stretched sparks, glowing embers, blood mist, and underwater bubbles (`enhanced`), GPU-instanced across OpenGL & Vulkan.
  - **Analytical GPU Underwater Caustics (`r_caustics`):** Single-pass dual-layer procedural Voronoi/wave caustics shaded directly in world/entity fragment shaders on submerged geometry (zero extra geometry passes, subtle depth attenuation & chromatic tint).
  - **Single-Bounce Planar Reflections (`func_reflect` / `r_reflectivewater`):** Oblique-frustum-clipped planar reflection target shared by OpenGL & Vulkan for Lazarus `func_reflect` mirrors and opt-in Fresnel water reflections, bounded by strict 1-plane/resolution budgets.
  - **Classic Q2 Dynamic-Light Shadowmaps (`r_shadowmaps_classic_dlights`):** Superior modern replacement for KMQuake2's hard-edged CPU stencil shadow volumes — routes classic `q2` dynamic weapon/projectile/explosion lights through fnTech2's existing GPU-resident PCF/EVSM/PCSS shadowmap pipeline with zero CPU silhouette extraction.

### Shortfall K3 — Ultrawide HUD Anchoring, 4-Digit & HD HUD Scaling, Viewmodel UI, Vector Crosshairs, SP Telemetry, & Mod Drag-and-Drop

- **Why users choose KMQuake2 (and Yamagi):**
  - On 21:9 / 32:9 ultrawide and triple-monitor surround setups, KMQuake2 anchors the HUD inside a comfortable 16:9 or 4:3 inner safe area instead of stretching elements to extreme peripheral edges.
  - KMQuake2 auto-squeezes **4-digit HUD numbers** (`cl_hud_squeezedigits`) for mods with >999 health/armor/ammo and auto-scales 128×128 HD HUD icons properly.
  - Viewmodel FOV (`r_gunfov` / `cl_gunfov`), handedness, weapon visibility, customizable crisp crosshairs, and SP HUD telemetry (`FPS`, `Speed`, `Timer`, `Kills/Secrets`) are immediately accessible without console diving.
- **Verified fnTech2 shortfall:**
  - `scr_safe_zone` (`src/client/screen.c:1701`) is an unexposed 0–25% uniform inset rather than an explicit ultrawide/surround aspect anchor (`4:3` / `16:9` / `21:9` / `Full`).
  - Classic HUD digit rendering assumes 3-digit retail widths and lacks automatic 4-digit squeeze.
  - `cl_gunfov`, `cl_gun`, `cl_gun_x/y/z`, `cl_gunalpha`, `hand`, and `bobskip` exist in `src/client/main.c:2993-2999, 3096-3098` but are **missing from modern RmlUi Settings and classic Video/Effects menus** (and `r_gunfov` Yamagi alias does not exist).
  - Crosshairs rely solely on `ch*.pcx`/`ch*.tga` pics (no built-in crisp procedural vector crosshairs with outline/gap/thickness/spread feedback).
  - Quake 1 has `scr_showtimer` / `scr_showspeed` (`Q1-07`), but Quake II profiles have no one-click SP HUD telemetry toggles (`FPS`, `Frame Time`, `Speedometer`, `Level Timer`, `Kills/Secrets`).
  - Live bug found: `src/client/presets.c` (lines 98, 119, etc.) and `src/client/ui_rmlui/rml_runtime.cpp:195` write `"r_crt"`, whereas OpenGL (`src/refresh/main.c:2849`) and Vulkan (`src/rend_vk/vk_postprocess.c:1638`) actually read `"r_crtmode"`.
- **Ideal fnTech2 revision (`UXLN-08`):**
  - **Ultrawide & Surround HUD Aspect Anchoring (`scr_hud_aspect`: `auto` | `4:3` | `16:9` | `21:9` | `full`)** working across classic HUD, Modern RmlUi HUD, and Q1 status bar.
  - **4-Digit Auto-Squeeze & HD Icon Scaling (`cl_hud_squeezedigits`)** so high-stat mods and 128×128 HD icon packs never clip or blow up.
  - **First-Class Viewmodel & Crosshair Settings:** Expose `cl_gunfov` (with `r_gunfov` Yamagi alias), `cl_gun`, `hand`, `cl_gun_x/y/z`, `cl_gunalpha`, and `bobskip` in both classic and modern UIs; add clean-room **procedural vector crosshairs** (cross, dot, circle, T, bracket, adjustable thickness/gap/outline/color/alpha/health-tint/dynamic-hit-pulse) requiring zero external image packs.
  - **Cross-Profile SP HUD Telemetry & Console/Screenshot Polish:** Unified UI toggles for `FPS`, `Frame Time`, `Speedometer (ups)`, `Level Timer`, and `Kills / Secrets` counter across `q2`, `kmq2`, `q2re`, and `q1`; clean-room `^0`–`^9` colored text support for KMQuake2/mod chat without breaking classic high-bit green text; and auto-named screenshots (`<profile>_<map>_YYYY-MM-DD_HH-MM-SS.png`).
  - **Launcher Drag-and-Drop & Companion GPL Module Manager:** Drag-and-drop `.zip`/`.pk3`/`.pkz`/mod folders directly into `fntech2-launcher` (installing safely into isolated `homedir`, never into read-only retail directories), per-mod launch presets, and the engine-only-compliant Companion GPL Game-Module Manager described in Shortfall Y5.
  - **Preset/UI cvar hygiene:** Fix `r_crt` ↔ `r_crtmode` across `presets.c` and `rml_runtime.cpp`.

## 5. Summary of roadmap additions

All seven new tasks are assigned stable IDs, placed in [`roadmap/version-1.md`](roadmap/version-1.md#after-10) (*After 1.0*, preserving the proposed 24-task 1.0 gate), and wired into their owning category documents:

| New Task ID | Category Doc | Priority | Shortfalls Addressed | Summary |
| --- | --- | --- | --- | --- |
| **CORE-03** | [`roadmap/foundation.md`](roadmap/foundation.md) | P2 | Y3 | Borderless fullscreen & multi-monitor picker, rotating quicksave/autosave ring (`F6`/`F9`), `cl_loadpaused`, opt-in CRC-verified classic map `.ent` fixes, and per-mod config isolation |
| **Q2CL-03** | [`roadmap/games.md`](roadmap/games.md) | P2 | K1 | General KMQuake2 / Lazarus campaign & mod profile (`kmq2`, 32/64-bit ABI, extended limits, `.pk3`, `.savz`, `scripts/*.arena` + levelshots, OpenGL/Vulkan world+model `.script` shaders) |
| **REND-06** | [`roadmap/rendering.md`](roadmap/rendering.md) | P2 | K2 | Optional atmospheric & combat visual FX suite (lit BSP-clipped world decals, tiered procedural GPU particles, single-pass underwater caustics, planar mirrors/reflective water, classic-Q2 dynamic-light shadowmaps) |
| **REND-07** | [`roadmap/rendering.md`](roadmap/rendering.md) | P2 | Y2 | Authentic 1997 Software-Look GPU pipeline (`Software (1997)` preset, cross-profile colormap `r_dither`/`r_scale`/nearest lightmaps/square particles/unfiltered 2D), `gl_zfix` + non-cheat `gl_znear`, and OpenGL ES 3.0 / CPU software-GL fallback qualification |
| **AUD-02** | [`roadmap/ux-audio-input.md`](roadmap/ux-audio-input.md) | P2 | Y4 | Live OpenAL output hotplug recovery (`ALC_SOFT_system_events`/`alcReopenDeviceSOFT`), in-menu Device/HRTF/Backend/Spatial controls, classic `s_bsp_soundpos`, and soundtrack UX polish |
| **INP-02** | [`roadmap/ux-audio-input.md`](roadmap/ux-audio-input.md) | P2 | Y1 | Native SDL3 gravity-aligned gyro aiming (RWS, auto/manual calibration, ratcheting), Flick Stick, adaptive stick turn-boost + presets, and combat/audio-envelope haptics with gyro dampening (fixing `in_gamepad_rumble` ↔ `joy_rumble`) |
| **UXLN-08** | [`roadmap/ux-audio-input.md`](roadmap/ux-audio-input.md) | P2 | K3, Y5 | Ultrawide HUD aspect anchoring, 4-digit/HD HUD scaling, viewmodel & procedural vector crosshair UI, cross-profile SP telemetry, screenshot/console polish, `r_crt` ↔ `r_crtmode` fix, and Launcher drag-and-drop mod + Companion GPL Module Manager |

## 6. Unrelated source defects discovered during scrutiny

1. **`r_crt` vs. `r_crtmode` cvar mismatch:** `src/client/presets.c` (`k_preset_*`, lines 98, 119, 140, 161, 182, 203, 224) and `src/client/ui_rmlui/rml_runtime.cpp:195` read/write `"r_crt"`, while both renderers actually register and inspect `"r_crtmode"` (`src/refresh/main.c:2849`, `src/rend_vk/vk_postprocess.c:1638`). As a result, the *Retro CRT* preset and Modern UI CRT toggle do not toggle the renderer CRT pass. Tracked in `UXLN-08`.
2. **`in_gamepad_rumble` vs. `joy_rumble` cvar mismatch (and unwired gameplay rumble):** `src/client/ui_rmlui/rml_runtime.cpp:221` binds `"in_gamepad_rumble"`, whereas `src/client/gamepad.c:566` registers `"joy_rumble"`, and `IN_Gamepad_Rumble()` is currently called only by `joy_rumble_test` (`src/client/gamepad.c:99-101`). Tracked in `INP-02`.
3. **Classic vs. Modern quicksave slot mismatch:** `src/client/ui_rmlui/rml_runtime.cpp:1158` invokes `save quick`, whereas `src/client/ui/q2pro.menu:305-343` only enumerates `save0`..`save15` and `src/server/save.c` lacks `quicksave`/`quickload` commands, leaving Modern UI quicksaves invisible to classic Load Game menus. Tracked in `CORE-03`.
4. **Unexposed OpenAL device/HRTF controls:** `al_device` and `al_hrtf` (`src/client/sound/qal.c:203-204`) have no menu bindings in either classic `Sound Setup` or Modern RmlUi Settings. Tracked in `AUD-02`.
