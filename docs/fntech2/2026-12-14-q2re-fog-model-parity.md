# 2026-12-14 — Quake II Rerelease (`q2re`) fog model parity (q2dm1 intermission vs Q2REX)

Machine-readable companion:
[`2026-12-14-q2re-fog-model-parity.json`](2026-12-14-q2re-fog-model-parity.json).

## Summary

Side-by-side screenshots of `q2dm1` at the deathmatch intermission point were
captured with default ("standard") settings in Q2REX 0.18.0-dev
(`quake2rex_steam.exe`, a replacement executable for the retail Quake II
Rerelease, Vulkan backend) and fnTech2 (`q2re` profile, default OpenGL backend,
`balanced` experience preset). Baked level lighting already matched once fog
was disabled in both engines. The visible difference came from fog alone. Two
fog-model differences were measured from the screenshots, fixed for the `q2re`
profile in OpenGL and Vulkan, and checked again with new screenshots.

The comparison was black-box: only screenshots were compared, using the user's
legitimate installation and an isolated `-userpath`/`homedir` under `.tmp/`. No
engine code from Q2REX or KEX was read or used. MMREX (`baseq2/game_x64.dll`)
is GPL-2.0. Its published source was read only to understand how it chooses the
intermission camera and loads entity overrides. None of that code was
incorporated.

## Observed facts

- Capture conditions: 1024×768 windowed (Q2REX's default
  `v_windowed_width/height`), `deathmatch 1`, `g_dm_do_warmup 0`,
  `g_map_pick 0`, `putaway` closes MMREX's join menu, and the not-yet-joined
  client sits at `info_player_intermission`.
- Camera: MMREX loads `baseq2/maps/q2dm1.ent`, which sets the intermission
  `angles` to `0 72 0` (the BSP's own value is `25 72 0`). MMREX opens it with
  `fopen()` relative to the process working directory. The KEX/Q2REX working
  directory is the rerelease directory. fnTech2's Win32 startup pins the working
  directory to the executable's directory, so a fnTech2 executable outside the
  install never loads MMREX's override (see *Open issues*). For these captures
  the `.ent` file was temporarily copied into the gitignored build directory.
- `q2dm1` worldspawn fog: `fog_color 1 0.666667 0`, `fog_density 0.02`, no
  `fog_sky_factor` (the game sends `skyfactor 0`), and height fog with density
  `0.001`.
- Q2REX `r_bloom 0` vs `1`: pixel-identical output (MAE 0.00), so bloom plays no
  part here.
- Q2REX `r_enablefog 0` compared with fnTech2 `gl_fog 0`: every region was
  within 0.999–1.027× in luminance, with MAE 0.46–3.4 (texture-filter
  noise). The lightmap and lightstyle pipelines match.
- Fog fraction fit (sRGB, per pixel, from fog-on vs fog-off pairs of the same
  view):
  - fnTech2's planar-depth `1-exp(-(k·z)²)` underestimated the Q2REX fog
    fraction by a median of −0.0130 (MAE 0.0156).
  - Using the Euclidean eye distance `r = z·sqrt(1+tx²+ty²)` with no extra
    scale gives a median error of −0.0002 (MAE 0.0042). The best-fit scale is
    exactly 1.0. The exponential (non-squared) variants fit much worse
    (MAE > 0.12).
  - Q2REX sky pixels carry a fog fraction of 0.05–0.17 even with
    `skyfactor 0`. It grows toward the horizon and the screen edges, which
    matches distance fog evaluated at the in-place sky brush faces.

## Implementation

- `refdef_t::fog_radial` (engine-internal) is set by the client only when
  `Com_GameIsQ2RE()`. All other profiles, including classic `q2` with q2repro
  fog, Kingpin, Anachronox and RLIT atmospheres, keep the existing planar-depth
  fog unchanged.
- OpenGL: a new `GLS_FOG_RADIAL` state bit. It requests the world-position
  varying (`GLS_FOG_WORLDPOS`) in every vertex path. Global and height fog then
  use `length(v_world_pos - u_vieworg.xyz)`. Sky brush faces drawn in place
  (`GLS_SKY_MASK` via `tess.c`) get `glr.fog_bits_sky_brush`, which is global
  distance fog followed by the existing `sky_factor` blend. The projected
  classic skybox (`sky.c`) has no real surface distance and keeps the
  `sky_factor`-only path.
- Vulkan: `VK_FOG_RADIAL` (bit 3) in the fog UBO flags. Every fog site in
  `vk_entity`, `vk_entity_unlit_fx`, `vk_entity_gpu_bmodel_texture_replace`,
  `vk_world_shadow` and `vk_world_texture_replace` uses the Euclidean distance.
  The `vk_world_sky.frag` portal (brush) path applies distance fog. The
  camera-relative fallback cube does not. SPIR-V headers were regenerated.

## Inferences (not yet verified)

- How distance fog and a non-zero `fog_sky_factor` combine on sky faces was not
  observable on `q2dm1`. The chosen order (distance fog, then `sky_factor` mix)
  is an inference.
- The reference is Q2REX. Retail `quake2ex_steam.exe` was not captured because
  it ignores `-userpath` and would write into the user's Saved Games directory.
  Q2REX states that its fog changes do not affect q2dm1's map-visibility
  correction ("q2dm1 … left unchanged").

## Results (default settings, 1024×768, q2dm1 intermission)

| Region | Before (fn/ref luma) | After OpenGL | After Vulkan |
| --- | ---: | ---: | ---: |
| global | 0.947 | 1.008 | 1.008 |
| sky | 0.821 | 1.026 | 1.025 |
| upper wall | 0.994 | 1.010 | 1.009 |
| right wall | 0.980 | 1.007 | 1.007 |
| floor | 0.971 | 0.999 | 1.000 |
| stairs | 0.996 | 1.005 | 1.005 |
| distant doorway | 0.792 | 1.002 | 1.002 |

Per-region MAE after the fix is 0.6–3.1 (8-bit). What remains is
texture-filtering noise and item animation; the level lighting matches. The
Vulkan build with the radial flag forced off gives back the "before" numbers
(0.947 global, 0.792 doorway), which confirms the flag alone causes the change.

## Remaining differences (not lighting)

- Item models (the MMREX medkits) look brighter and more saturated in Q2REX.
  Q2REX documents its own learned 32-unit model-lighting grid. This was not
  examined further.
- A distant floor grate is drawn as a sharp alpha-tested checker in Q2REX but
  as a flat averaged surface in fnTech2 (texture/material sampling, not
  lighting).
- Small time-dependent differences from item bob and rotation.

## Open issues

- fnTech2 does not run Q2RE native game modules with the rerelease
  installation directory as the working directory. Modules that use
  CWD-relative stdio (MMREX: `baseq2/maps/<map>.ent`, match records) therefore
  behave differently when `fntech2.exe` lives outside the install.
  `game3_proxy` already applies a basedir working directory for
  AQtion/D-Day/Paintball 2. Q2RE needs an equivalent, narrowly scoped
  boundary.
