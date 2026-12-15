# Screenshots, Demos, and Captures

fnTech2 captures clean render-target screenshots on both OpenGL and Vulkan,
organizes them automatically by game and map, and provides built-in demo
recording and timeline scrubbing.

## Taking screenshots

Press `F12` (default bind) or run `screenshot` in the [Console](CONSOLE.md).

| Command | Output |
| --- | --- |
| `screenshot` | Saves a screenshot in your configured format (`png` by default) |
| `screenshotjpg` | Saves a JPEG screenshot |
| `screenshottga` | Saves an uncompressed TGA screenshot |
| `screenshotpfm` | Saves a linear float `.pfm` capture when using the linear HDR pipeline (`r_colorPipeline linear`) |

### Automatic timestamped naming

By default (`r_screenshot_timestamp 1`), screenshots are named automatically
using your active profile, map name, and date/time:

```text
q2re_base1_2026-12-15_18-42-05.png
q1_e1m1_2026-12-15_18-43-19.png
```

If you take multiple shots within the same second, fnTech2 appends `_01`, `_02`,
and so on so earlier shots are never overwritten. Set `r_screenshot_timestamp 0`
to restore classic sequential naming (`r_screenshot_template`, default
`quakeXXX`).

## Where screenshots and videos are saved

- **Standard desktop installs:** Screenshots save under your OS Pictures folder
  (`Pictures/fnTech2/<profile>`) and videos under your OS Videos folder
  (`Videos/fnTech2/<profile>`), keeping them easy to find without digging into
  hidden app-data folders.
- **Portable mode or explicit `+set homedir`:** Captures stay isolated inside
  `<homedir>/<gamedir>/screenshots` and `<homedir>/<gamedir>/videos`.
- **Custom folder:** Change `fs_screenshotPath` or `fs_videoPath` to `system`,
  `homedir`, or any custom directory — or click **Choose folder…** in
  **Settings → Files & Storage**. Run `openScreenshotsFolder` from the console
  to jump straight to your captures.

## Recording and scrubbing demos

fnTech2 records and plays classic `.dm2` (Protocols `25`–`36`), Quake II
Rerelease KEX `2022`/`2023` + `1038`, `.mvd2`, Quake 1 `.dem`, and
QuakeWorld/HexenWorld `.qwd` demos:

```cfg
record my_run
stop
demo my_run
```

- **Automatic demo recording:** Set `cl_autorecord 1` to automatically record
  timestamped demos (`auto_<map>_YYYYMMDD_HHMMSS`), and `cl_autorecord_max` to
  cap how many auto-recordings are kept on disk.
- **Interactive demo scrubber:** Leave `scr_demobar 1` and `cl_demo_shortcuts 1`
  enabled for a clickable playback bar and quick controls:
  - `Space` — pause or resume (`demo_pause`)
  - `,` / `.` — step backward or forward
  - `[` / `]` — slow down or speed up (`demo_speed` / `demo_setspeed`)
  - `0`–`9`, `Home`, `End` — jump across the demo timeline (`seek` /
    `demo_seek`, `demo_rewind`, `demo_ff`)

## Planned capture additions

Additional pro capture features — customizable format tokens, clipboard copy,
viewpos camera sidecars, levelshot/cubemap shortcuts, and built-in FFmpeg
demo-to-video recording — are tracked under `UXLN-10` on the
[Development Roadmap](fntech2/ROADMAP.md).
