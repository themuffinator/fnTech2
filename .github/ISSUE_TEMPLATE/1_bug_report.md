---
name: 'Report a bug'
about: 'Create a bug report for fnTech2'
title: ''
labels: ''
assignees: ''

---

### Before reporting bugs

Please verify the issue reproduces on the latest fnTech2 build and check the
[Compatibility Ledger](../../docs/fntech2/COMPATIBILITY.md) to see whether it
is an already tracked limitation for your game profile.

### Environment & profile information

Provide the following details:
- **fnTech2 version / commit**: (output of `version` in console)
- **Game profile (`com_gameProfile`) & mod/expansion**: (e.g., `q1`, `q1re`, `hexen2`, `q2` + `xatrix`/`zaero`, `q2-demo`, `q2-test`, `q2re`, `sin`, `heretic2`, `kingpin`, `daikatana`, `sof`, `anachronox`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`, `ufoai`)
- **Executable & CPU architecture**: (`fntech2` / `fntech2.ded` / `fntech2-launcher`; Windows x64, Windows x86, Linux x64/ARM64, Steam Deck, or macOS ARM64)
- **Renderer & preset**: (`r_renderer opengl` or `vulkan`, active preset, `ui_backend classic` or `modern`)
- **OS, GPU & driver version** (on Linux, also note distribution and X11/Wayland/SDL3 session)

### Reproduction steps

Steps (and exact command line, if applicable) to reproduce the behavior.

### Expected behavior

A clear and concise description of what you expected to happen.

### Actual behavior

A clear and concise description of what actually happened.

### Screenshots

If reporting visual or UI glitches, include engine `screenshot` captures (OpenGL
and Vulkan side by side if relevant).

### Log file

Attach the log created by launching `fntech2 +set developer 1 +set logfile 1`
(with an isolated `+set homedir`).

### Crash reports

If fnTech2 crashes, provide a crash dump/stack trace (Windows) or a backtrace
(Linux/macOS via `gdb ./fntech2 --args [...]` and `bt`).

### Compilation issues

If reporting a build issue, provide your `meson setup` command line, compiler
version, and full build output.
