# Display, Windowing, and Renderers

fnTech2 gives you two full renderers — **OpenGL** and **Vulkan** — plus
borderless and exclusive fullscreen modes, multi-monitor placement, widescreen
and ultrawide HUD anchoring, linear HDR output, and era-authentic retro
displays. Every setting works from both the in-game menus and the
[Console](CONSOLE.md).

## Choosing a renderer (OpenGL or Vulkan)

OpenGL is the default renderer because it runs almost everywhere, including
older GPUs and software fallbacks. Native **Vulkan** runs in-process with zero
extra setup and can be switched live without restarting the engine:

- Open **Settings → Video** (Classic or Modern RmlUi UI) and change
  **Renderer** between `opengl` and `vulkan`.
- Or type in the console:

```cfg
r_renderer vulkan
vid_restart
```

Switch back to OpenGL at any time with `r_renderer opengl` followed by
`vid_restart`. On hardware without a Vulkan 1.0 driver, fnTech2 falls back to
OpenGL cleanly.

> [!TIP]
> When switching display settings in the Modern RmlUi Settings menu, fnTech2
> opens a 15-second **Keep or Revert** confirmation prompt so a bad resolution
> or refresh rate automatically restores itself if you do not confirm.

## Windowed, borderless, and fullscreen modes

| Setting | Values | What it does |
| --- | --- | --- |
| `vid_fullscreen` | `0`, `1`, `2+` | `0` windowed, `1` borderless desktop fullscreen, `2+` exclusive monitor mode index |
| `r_noborder` | `0` / `1` | Removes the window border in windowed mode; Alt+drag moves the window and snaps to monitor edges on Windows |
| `vid_display` | `0`, `1`, ... | Picks which monitor the window opens on (`vid_displays` lists all monitors and work areas) |
| `r_displayRefresh` | `0` or Hz | Sets an explicit exclusive fullscreen refresh rate (`0` keeps the mode or desktop rate) |
| `vid_restart fast` | command | Resizes or switches windowed/borderless modes while reusing the existing OS window |

Press `Alt+Enter` at any time to toggle between windowed and fullscreen mode.
fnTech2 automatically keeps windows inside your monitor work area and restores
window state across display changes and DPI transitions.

## Frame pacing and VSync

fnTech2 decouples high-refresh display rendering from fixed game simulation
ticks (such as Quake 1's `72 Hz` physics and Quake II's `10 Hz`/`40 Hz` server
rate) without spinning a CPU core at 100%:

- Use `r_maxfps` to set an explicit frame cap (or `0` for uncapped).
- Use `gl_swapinterval` (`0` off, `1` standard VSync, `-1` adaptive VSync /
  `FIFO_RELAXED` when supported).
- Use `cl_pause_on_unfocus 1` if you want single-player games to pause when you
  Alt+Tab away.

## Resolution scaling, anti-aliasing, and sharpening

| Setting | Default | What it does |
| --- | --- | --- |
| `gl_resolution_scale` / `r_resolutionscale` | `1.0` | Internal render scale from `0.1` (retro low-res) to `2.0` (supersampling) |
| `r_resolutionscale_filter` | `0` | `0` smooth linear upscale, `1` crisp nearest-neighbor upscale |
| `gl_multisamples` / `r_multisamples` | `0` | True MSAA (`0`, `2`, `4`, `8`) across both OpenGL and Vulkan |
| `r_anisotropy` / `gl_anisotropy` | `1` | Anisotropic texture filtering (`1` to `16`) |
| `r_cas` | `0` | Opt-in Contrast Adaptive Sharpening upscale pass |
| `r_taa` | `0` | Opt-in Halton-jittered temporal anti-aliasing |

## Widescreen, ultrawide HUD, and classic 4:3

By default fnTech2 uses Hor+ field of view scaling so 16:9, 21:9, and 32:9
displays widen your horizontal view naturally without stretching sprites or
cutting off the top and bottom of the screen.

- **Ultrawide HUD anchoring (`scr_hud_aspect`):**
  - `0` — full-width HUD anchored to the outer screen edges.
  - `1` — clamp HUD elements to a centered `16:9` region on ultrawide monitors.
  - `2` — clamp HUD elements to a centered `4:3` region.
  - `3` — clamp to a custom ratio set by `scr_hud_aspect_custom`.
- **Overscan safe zone:** Raise `scr_safe_zone` (`0.0` to `0.1`) on TVs that
  crop screen edges.
- **Classic 4:3 pillarbox & DOS aspect:** Set `r_crop_43 1` (or `r_pillarbox 1`)
  for centered 4:3 bars, and `r_pixel_aspect 1.2` for classic DOS 320×200 /
  640×400 vertical pixel stretch.
- **4-digit HUD counters:** `cl_hud_squeezedigits 1` automatically narrows
  4-digit health, armor, or ammo numbers so they never collide with nearby
  icons.

## Gamma safety and Linear HDR output

fnTech2 applies brightness and gamma inside its shader pipeline by default
(`r_ignorehwgamma 1`) so Alt+Tabbing or crashing never leaves your desktop
monitor washed out.

To enable scene-referred linear HDR rendering and OS HDR monitor output:

```cfg
r_colorPipeline linear
r_hdrDisplay 1
```

If your display or OS does not advertise HDR output, fnTech2 renders in linear
HDR internally and tone-maps cleanly to SDR without losing your settings. For
linear HDR captures, see [Screenshots and Captures](SCREENSHOTS.md).

## Troubleshooting display problems

- **Black screen or flicker after switching to Vulkan:** Start with
  `+set r_renderer opengl` to force OpenGL and check your GPU driver version.
- **Window opens off-screen after unplugging a monitor:** Run `vid_display 0`
  and `vid_restart` to snap back to your primary display.
- **Low frame rate on integrated or older GPUs:** Run `preset lowpower` or
  `preset competitive` (see [Visuals, Presets, and HUD](VISUALS.md)) to disable
  heavy post-processing and shadowmaps immediately.
