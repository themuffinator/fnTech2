# CORE-05 Qualification Record: User File Accessibility, Cache Separation & Files & Storage UI

> **Date:** 15 December 2026
> **Roadmap Task Closed:** `CORE-05` ([`docs/fntech2/roadmap/foundation.md`](roadmap/foundation.md))
> **Verdict:** **PASS** — `PROF` (4 / 4) and `CORE` (5 / 5) are now **100% closed** across Windows x64, Windows x86 (`-Dwerror=true`), and WSL2 Linux x64.

## Scope Implemented

1. **Separated Regenerable Cache Root (`fs_cachepath`, [`inc/common/storage.h`](../../inc/common/storage.h), [`src/common/storage.c`](../../src/common/storage.c)):**
   - Resolves deterministic per-mode storage roots via `FS_Storage_ResolvePaths`:
     - **Normal OS mode:** `%LOCALAPPDATA%\fnTech2\Cache` (Windows), `$XDG_CACHE_HOME/fntech2` or `~/.cache/fntech2` (Linux), `~/Library/Caches/fnTech2` (macOS).
     - **Portable mode (`portable.cfg` / `portable.txt`):** `<exeDir>/user/cache`, keeping all saves, configs, media, and caches self-contained beside the executable.
     - **Isolated CLI `+set homedir` mode:** `<homedir>/cache`, preserving test and per-profile sandbox isolation without touching OS user profiles.
   - Wired all regenerable runtime caches into the separated cache root:
     - OpenGL program cache (`src/refresh/shader.c` -> `<cache>/<profile>/gl_program_cache.bin`).
     - Vulkan pipeline cache (`src/rend_vk/vk_main.c` -> `<cache>/<profile>/vk_pipeline_cache.bin`).
     - Recast/Detour `.fnnav` navigation cache (`src/server/bot_bridge.c` -> `<cache>/<profile>/navcache/*.fnnav`, with read fallback to legacy VFS `navcache/`).

2. **OS Media Routing & Fail-Closed File-Manager Commands (`fs_screenshotPath`, `fs_videoPath`, [`src/windows/system.c`](../../src/windows/system.c), [`src/unix/system.c`](../../src/unix/system.c)):**
   - Supports `auto` (homedir), `system` (`Pictures/fnTech2` & `Videos/fnTech2` on Windows/Linux, `Movies/fnTech2` on macOS when not in portable or isolated-homedir mode), or a validated absolute custom directory path (`FS_Storage_ValidateCustomPath` rejects relative paths, `..` traversal, control characters, and shell metacharacters).
   - Wired OpenGL (`src/refresh/images.c`) and Vulkan (`src/rend_vk/vk_main.c`) screenshot writes to honor `fs_screenshotPath`.
   - Added console commands: `paths`, `cache_clear`, `openHomeFolder`, `openSaveFolder`, `openConfigFolder`, `openScreenshotsFolder`, `openVideosFolder`, `openDemosFolder`, `openLogsFolder`, `openCrashesFolder`, `openCacheFolder`, plus native SDL3 folder pickers (`pickScreenshotsFolder`, `pickVideosFolder`, `pickCacheFolder` via `SDL_ShowOpenFolderDialog`, polled non-blockingly in `Qcommon_Frame`).
   - Fail-closed behavior: OS folder openers and native folder pickers refuse safely on `fntech2.ded` dedicated servers, headless sessions (`com_headless`), and SteamOS Gaming Mode (`STEAM_GAMEPADUI=1` / `SteamDeck=1` with `GAMESCOPE_WAYLAND_DISPLAY`).

3. **Safe Regenerable-Cache Cleaner (`FS_Storage_CanCleanCacheRoot`, `FS_Storage_IsSafeCacheFile`, `FS_Storage_CleanCacheDir`):**
   - Refuses to clean if the target cache root equals or is a parent of the user home/saves/config root or a filesystem root.
   - Removes strictly allowlisted regenerable cache artifacts (`.bin`, `.fnnav`, `.cache`, `.vkcache`, `.glcache`, `.mipcache`, `.tmp`) and never deletes `.sav`, `.cfg`, `.dm2`, `.png`, or other user data.

4. **Classic & Modern RmlUi Files & Storage Screen:**
   - Classic UI (`src/client/ui/q2pro.menu`): added `files & storage` menu under Options exposing `fs_screenshotPath`, `fs_videoPath`, `fs_cachepath`, Print Paths, Open Folder actions, Native Folder Pickers, and Clear Regenerable Caches.
   - Modern RmlUi UI (`src/client/ui_rmlui/assets/settings.rml`, `rml_runtime.cpp`, `rml_bridge.cpp`, `rml_host.c`): added Settings Tab 8 (**Files & Storage**, `+ui_modern_open settings 7`) displaying live mode badge, cache summary, all 9 user/cache directories with live file counts & formatted sizes, Open buttons, native SDL3 Pick buttons, Reset Paths, and Clear Caches.

## Verification Evidence

### Automated Builds & Unit Tests

| Target | Toolchain / Flags | Result |
| --- | --- | --- |
| Windows x64 (`meson/build/win64-dev`) | MSVC 19.50 | `fntech2.exe`, `fntech2.ded.exe`, `core_features_tests` (PASS), `rmlui_core_tests` (PASS) |
| Windows x86 (`meson/build/win32-dev`) | MSVC 19.44 (`-Dwerror=true`) | `fntech2.exe`, `fntech2.ded.exe`, `core_features_tests` (PASS), `rmlui_core_tests` (PASS) |
| WSL2 Linux x64 (`/var/tmp/fntech2-linux-build`) | GCC 13.3.0 | `fntech2`, `fntech2.ded`, `core_features_tests` (PASS), `rmlui_core_tests` (PASS) |

`test_storage_paths_and_safe_cache_cleaner` in [`tests/core_features_tests.c`](../../tests/core_features_tests.c) verifies normal/portable/isolated-homedir resolution, `system` OS media routing vs. portable/isolated preservation, custom-path traversal/metacharacter rejection, safe cache-root containment guards, allowlisted cache-file matching, directory byte measurement, and destructive-safety (`cache_clear` removes `.fnnav`/`.bin`/`.cache` while preserving `.sav`/`.cfg`).

### Live Runtime Probes (`Win64`, `Win32`, `WSL2 Linux x64`)

All 6 live probes executed with isolated `+set homedir` and `+set vid_fullscreen 0`, zero `Z_LeakTest` leaks, and `rc=0`:

- **`win64_ded_q2re` (`fntech2.ded.exe`, `q2re`):** Confirmed `mode=isolated-homedir`, `.fnnav` written to `cache\q2re\navcache\q2dm1_h0_5f3229cffd18f231.fnnav`, `openSaveFolder` & `pickScreenshotsFolder` fail-closed on dedicated servers, and `cache_clear` removed `.fnnav` while preserving `baseq2/save/keepme.sav` and `baseq2/keepme.cfg`.
- **`win32_ded_q2` (`fntech2.ded.exe` x86, `q2`):** Confirmed `.fnnav` written to `cache\q2\navcache\q2dm1_h0_e7f3e98cbe26772a.fnnav`, fail-closed server guards, and safe `cache_clear` preserving saves/configs.
- **`win64_classic_storage_gl` (`fntech2.exe`, OpenGL, Classic UI, `STEAM_GAMEPADUI=1`):** Confirmed `gl_program_cache.bin` written to `cache\q2re\`, `openSaveFolder` suppressed cleanly (`File manager commands are disabled in SteamOS Gaming Mode.`), and Classic `storage` menu rendered cleanly (`core05_classic_storage_gl.png`, `8,184 B`).
- **`win64_modern_storage_gl` (`fntech2.exe`, OpenGL, Modern RmlUi, `+ui_modern_open settings 7`):** Confirmed `gl_program_cache.bin` separated under `cache\q2re\` and Modern Tab 8 **Files & Storage** rendered cleanly (`core05_modern_storage_gl.png`, `93,013 B`).
- **`win64_modern_storage_vk` (`fntech2.exe`, Vulkan, Modern RmlUi, `+ui_modern_open settings 7`):** Confirmed `vk_pipeline_cache.bin` separated under `cache\q2re\` and pixel-identical Modern Tab 8 **Files & Storage** parity with OpenGL (`core05_modern_storage_vk.png`, `93,809 B`).
- **`linux64_ded_q1` (WSL2 Linux x64 `fntech2.ded`, `q1`, non-root `uid=65534`):** Confirmed `mode=isolated-homedir`, fail-closed `openSaveFolder`, and `cache_clear` deleting `cache/q1/test.cache` while preserving `id1/keep.sav`.
