# Visuals, Experience Presets, Crosshairs, and HUD

fnTech2 does not force a single visual style. Whether you want strict 1996–1998
software or 3dfx purism, clean high-visibility competitive clarity, or modern
lighting, PBR materials, and volumetric fog, you can switch styles live in one
click or fine-tune each option individually.

## Experience presets

Open **Settings → Presets** (or run `preset <name>` in the [Console](CONSOLE.md))
to switch cleanly across the full spectrum:

| Preset | Designed for |
| --- | --- |
| `vanilla` | Authentic retail presentation, classic lighting and menus, zero modern post-processing |
| `software` | 1997 256-color palette quantization and ordered Bayer dithering (`r_retro_software 1`) |
| `voodoo2` | 3dfx Voodoo2 16-bit RGB565 color depth and 4×1 DAC post-filter look |
| `psx` | PlayStation 1 vertex snap and affine texture warping aesthetic |
| `n64` | Nintendo 64 3-point texture filtering and VI anti-aliasing aesthetic |
| `crt` | Composable aperture/shadow-mask CRT curvature, scanlines, and phosphor glow (`r_crt`) |
| `lowpower` | Older laptops, integrated GPUs, and 32-bit systems prioritizing smooth FPS and low VRAM |
| `competitive` | High-FPS visibility with bloom, DOF, motion blur, and camera bob disabled |
| `balanced` | Crisp modern OpenGL/Vulkan defaults suited for most desktop GPUs |
| `quality` | High-resolution shadowmaps, enhanced liquids, soft particles, and ambient lighting |
| `ultra` | Full modern visual feature set: PBR materials, SSR, volumetrics, and maximum shadow detail |

Additional composable retro hardware and signal stages — including Rendition
Verite, Matrox Mystique, PowerVR, NTSC Composite/S-Video chroma (`r_signal_ntsc`),
1998 TFT LCD subpixels/ghosting (`r_display_lcd`), and Monochrome Amber/Green/White
CRT (`r_display_mono`) — can also be mixed freely from the Video menus.

## Modern lighting, liquids, and atmosphere

All modern graphics features work symmetrically on both OpenGL and Vulkan and
cost nothing when disabled:

- **Lighting modes (`r_lighting_mode`):** Choose `classic` (authentic lightmaps
  plus dynamic lights), `hybrid` (lightmaps enhanced with modern shadow-casting
  lights and sun shadows), `realtime` (physically-attenuated clustered
  shadowmapped lighting), `rt_hybrid` (Vulkan hybrid raytracing: raster primary
  visibility with raytraced soft sun & RIS local/dynamic light shadows,
  1-bounce colored diffuse GI, RTAO, off-screen GGX glossy reflections, and SVGF
  denoising), or `rt_full` (Vulkan full path tracing: raytraced primary
  visibility, alpha cutouts, optical Fresnel/Snell liquids, multi-bounce GI &
  reflections, SVGF denoising, and progressive still-camera convergence). Both
  raytracing modes run on hardware `VK_KHR_ray_query` when supported and fall
  back automatically to a compute-shader binned-SAH BVH on non-HW-RT GPUs and
  Win32 x86 (`r_rt_backend 0|1|2`), allocate `0 B` of VRAM when disabled, and
  fall back cleanly to `realtime` on OpenGL.
- **Enhanced liquids (`r_liquid_quality 0..4`, `r_liquid_lightmaps`):**
  Tiered water, slime, and volcanic lava rendering across OpenGL and Vulkan —
  perspective-correct 3D wave refraction with chromatic dispersion, Beer-Lambert
  depth absorption, Fresnel/planar/SSR reflections, animated shoreline foam,
  caustics, and interactive 2D wave-equation wakes and explosion ripples.
- **Enhanced effects & gore (`r_effects_quality 0..4`, `r_effects_gore`, `r_decals`):**
  Tiered GPU-instanced combat VFX mirroring `r_liquid_quality` across OpenGL,
  Vulkan, and all twenty-two id Tech 2 profiles (`0` Classic zero-cost bypass
  with `0 B` VRAM; `1`–`4` Low through Ultra): procedural `PERF-12` atlases
  cached in `fs_cachepath`, BSE organic mushroom-cloud explosions, 13-family 3D
  weapon and monster muzzle flashes anchored to live `r_gunfov` viewmodels,
  depth-validated refractive shockwave/heat distortion, PBR wet-blood oozing,
  dripping, and rain-diluted decals, multi-variant cooling impact marks, and
  wave-coupled projectile liquid penetration splashes (`r_effects_gore 0`
  toggles gore independently).
- **PBR materials and volumetrics:** Opt in to `r_pbr 1`, `r_parallax 1`, and
  `r_volumetrics 1` (raymarched) or `2` (compute froxels) for volumetric light
  shafts and local fog volumes.
- **Camera motion blur (`r_motionBlur`, `r_motionBlurStrength`, `r_motionBlurMax`):**
  Opt-in depth-reprojected camera motion blur (`1` Low 8-tap, `2` Medium 12-tap,
  `3` High 16-tap) with framerate-independent shutter scaling, IGN-jittered soft
  filtering, viewmodel & HUD exclusion, and automatic teleport/cut resets.
- **Stylized cel shading:** Enable `gl_celshading` / `vk_celshading` alongside
  quantized light bands (`r_celShadingSteps`) and optional world depth outlines
  (`r_celShadingWorld`).
- **Remastered MD5 models:** On `q2re` and `q1re`, toggle Nightdive remastered
  MD5 models live (`gl_md5_use 1|0` on `q2re`, `r_q1_md5 1|0` on `q1re`).

## Competitive visibility and accessibility

- **Player highlights (`cl_playerHighlight`):** Optional client-only rim-light
  and/or stencil outlines on multiplayer and co-op players with distinct
  teammate, enemy, and FFA colors (off in classic/retro presets).
- **Colored pickups and held weapons:** Optional tinting for weapons, armor, and
  powerups across `q1`, `q1re`, `q2`, and `q2re` so items remain legible in dark
  arenas.
- **Motion comfort:** Camera motion blur defaults to off (`r_motionBlur 0`),
  `bobskip 1` disables camera walk bobbing, and `cl_viewShake` (`0.0` to `1.0`)
  scales screen shake down.

## Resolution-independent vector crosshairs

In addition to classic image crosshairs (`crosshair`, `crosshair_image`),
fnTech2 renders zero-asset GPU SDF vector crosshairs that stay razor-sharp at
every resolution from 720p to 4K on both OpenGL and Vulkan:

| Setting | Values | What it controls |
| --- | --- | --- |
| `cl_crosshair_vector` | `0`–`5` | `0` off (classic crosshair), `1` classic cross, `2` dot, `3` circle-dot, `4` T-cross, `5` brackets |
| `cl_crosshair_size` | float | Arm length / radius in logical pixels |
| `cl_crosshair_thickness` | float | Line stroke width |
| `cl_crosshair_gap` | float | Center gap between arms |
| `cl_crosshair_outline` | float | Crisp dark outline thickness for contrast against bright skies |
| `cl_crosshair_dot` | `0` / `1` | Optional center dot |
| `cl_crosshair_color` / `cl_crosshair_alpha` | hex / float | Crosshair tint and opacity |
| `cl_crosshair_dynamic` | `0` / `1` | Subtle movement spread feedback |

## Viewmodel tuning and SP HUD telemetry

- **Viewmodel position & FOV:** Tune `cl_gunfov` (or synced alias `r_gunfov`),
  `hand` (`0` right, `1` left, `2` center), and fine offsets `cl_gunx`,
  `cl_guny`, `cl_gunz` directly in **Settings → Gameplay** (saved automatically).
- **Corner telemetry overlays:** Toggle `scr_showfps 1`, `scr_showframetime 1`,
  `scr_showspeed 1` (horizontal speed in units/sec), `scr_showtimer 1` (level
  timer), and `scr_showkills 1` (kills and secrets progress) across profiles,
  automatically anchored inside `scr_hud_aspect`.
- **Modern RmlUi menus:** The HiDPI retained RmlUi 6.3 interface
  (`ui_backend modern`, default) provides native controller navigation, retained
  console, and an interactive **Controller Test Panel** under
  **Settings → Controls**, with instant live rollback to zero-overhead classic
  menus (`ui_backend classic`).
