# Robustness and performance checks

On December 22, 2026, the x86 and x64 Windows builds of `d6aefd57` each
passed all 47 Meson tests. All 190 Python tests passed, including two
subtitle checks updated for the current HUD. The
[run record](2026-12-22-robustness-and-performance.json)
lists the installations, commands, fixtures and measurements. No compatibility
gate changed.

## What changed

- Nested parallel loops now run on the caller. They use the unused part of
  the parent job's scratch space, so they can finish even with one worker.
  Tests cover alignment, resets inside a child and a final chunk ending at
  `UINT32_MAX`.
- The loose-file index stores smaller hash entries, compares full paths on
  collisions and lists files in one pass through the string pool. Incomplete
  scans and failed updates fall back to filesystem probes. Archive order
  stays the same.
- OpenGL and Vulkan now share the 4,096-draw limit for 3D skies. Each
  instance visits only its mesh's primitives. A sky such as `unit1_` can
  also use `unit1`. Profile-specific files take precedence, with the exact
  name tried first within each scope. The glTF loader checks parent chains
  and handles nodes with more than 64 children.
- The software and OpenAL mixers group ambient loops in one pass. Merged
  OpenAL sounds can include emitters beyond the first 256. The mixer still
  limits individual voices. If a buffer is too small to read a full block,
  the queue keeps the audio available for a retry.
- The HUD reuses widget placements between preference changes. Reopening
  the HUD clears stale document state, and Revert restores the original
  designer settings. Hiding the chat feed leaves the typing prompt available.

## CPU measurements

These synthetic workloads isolate individual operations. They do not measure
game frame rates, disk throughput or total audio latency.

| Workload | Before | After |
| --- | ---: | ---: |
| Build an index of 100,000 paths | 104.0 M cycles | 68.5 M cycles |
| Check 100,000 paths and their extension masks | 114.2 M cycles | 108.6 M cycles |
| Walk that index 24 times | 107.9 M cycles | 42.5 M cycles |
| Build 200 sky draw lists with 4,096 instances each | 377 ms | 95 ms |
| Group 256 emitters into 64 sounds with precomputed gains | 23.58 µs | 1.47 µs |

The index and sky comparisons used `2085840d` as the baseline. Index wall
times varied across runs, particularly for individual lookups. The table
uses median thread cycles from 20 alternating trials per version. The sky
case places all instances on the last of 128 meshes. The sound benchmark
compares the new grouping helper against an equivalent nested loop.

The x64 HUD benchmark reported median resting times of 0.007–0.013 ms and
zero resting layout passes from 720p through 4K. The **menu benchmark still
failed**. In an isolated run, opening the title screen at 720p took 57.14 ms
against a 16 ms budget. Active settings updates exceeded their 2 ms 95th
percentile budget at 720p and 1080p. The thresholds were unchanged.

## Runtime checks and limits

The x86 dedicated server loaded `base1` in `q2` and `demo1` in `q2-test` using
their respective `gamex86.dll` modules. The x64 server loaded `base1` in
`q2re` using `game_x64.dll`. All three passed `jobsSelfTest` in deterministic
mode, reported the expected map and exited cleanly.

The x86 `q2` and x64 `q2re` clients each ran on OpenGL and Vulkan with a
synthetic one-triangle sky on `base1`. All four runs passed `jobsSelfTest`
with three workers. The engine reported the expected descriptor for each
lookup, submitted draws and returned to the stock sky when disabled. These
checks used logs. Visual parity and physical input remain untested.

With OpenAL Soft's No Output device, `q2re` reported `track02.ogg` playing,
paused and playing again. The device reopened after `snd_restart`. The
headless run needed “mute when unfocused” turned off in the test configuration.
Audible quality and physical device switching remain untested. A separate
code review found that ambient loops can go silent after cache eviction
until another sound request reloads the sample.

The rerelease module logged a timer warning on `base1` and skipped the
player configuration without a stable social ID. Neither blocked the local
session. Linux, macOS and retail network interoperability were outside this run.
