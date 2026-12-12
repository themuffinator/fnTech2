/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include "shared/shared.h"
#include "common/gamedll.h"
#include "common/game_manager.h"
#include "system/system.h"
#include "common/common.h"

#include <errno.h>

extern cvar_t   *fs_game;

static void *LoadGameLibraryFrom(const char *path)
{
    void *gamelib;

    fntech2_binary_arch_t bin_arch = Com_ProbeBinaryArchitecture(path);
    if (bin_arch != FNTECH2_ARCH_UNKNOWN && !Com_BinaryArchMatchesHost(bin_arch, CPUSTRING)) {
        Com_EPrintf("Cannot load game library '%s': binary targets %s, which is incompatible with this %s (%s) build of " PRODUCT ".\n",
                    path, Com_BinaryArchName(bin_arch), CPUSTRING, BUILDSTRING);
        return NULL;
    }

    Sys_LoadLibrary(path, NULL, &gamelib);
    if (!gamelib)
        Com_EPrintf("Failed to load game library: %s\n", Com_GetLastError());
    else
        Com_Printf("Loaded game library from %s\n", path);

    return gamelib;
}

static void *TryLoadGameLibraryPath(const char *path)
{
    if (os_access(path, X_OK)) {
        Com_DPrintf("Can't access %s: %s\n", path, strerror(errno));
        return NULL;
    }

    return LoadGameLibraryFrom(path);
}

static void *TryLoadGameLibraryFile(const char *libdir, const char *gamedir, const char *filename)
{
    char path[MAX_OSPATH];

    if (gamedir && gamedir[0]) {
        if (Q_concat(path, sizeof(path), libdir,
                     PATH_SEP_STRING, gamedir, PATH_SEP_STRING,
                     filename) >= sizeof(path)) {
            Com_EPrintf("Game library path length exceeded\n");
            return NULL;
        }
    } else {
        if (Q_concat(path, sizeof(path), libdir,
                     PATH_SEP_STRING, filename) >= sizeof(path)) {
            Com_EPrintf("Game library path length exceeded\n");
            return NULL;
        }
    }

    return TryLoadGameLibraryPath(path);
}

static const char *AqtionPlatformSubdir(void)
{
#if defined(_WIN32)
#if defined(_M_AMD64) || defined(__x86_64__)
    return "win64";
#elif defined(_M_IX86) || defined(__i386__)
    return "win32";
#else
    return NULL;
#endif
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return NULL;
#endif
}

static void *LoadGameLibraryForProfile(const fntech2_game_profile_t *profile,
                                       const char *libdir,
                                       const char *gamedir)
{
    char filename[64];

    for (unsigned i = 0;
         Com_GameManagerNativeModuleFilename(profile, CPUSTRING, LIBSUFFIX, i, filename, sizeof(filename));
         i++) {
        void *lib = TryLoadGameLibraryFile(libdir, gamedir, filename);
        if (lib)
            return lib;
    }

    // Standalone AQtion and D-Day multi-platform distributions may place game
    // binaries under <base_game>/<platform>/ (e.g. action/win64/gamex86_64.dll).
    if (profile &&
        (profile->module_abi == FNTECH2_MODULE_ABI_AQTION ||
         profile->module_abi == FNTECH2_MODULE_ABI_DDAY) &&
        gamedir && gamedir[0]) {
        const char *plat = AqtionPlatformSubdir();
        if (plat) {
            char sub[MAX_OSPATH];
            if (Q_concat(sub, sizeof(sub), gamedir, PATH_SEP_STRING, plat) < sizeof(sub)) {
                for (unsigned i = 0;
                     Com_GameManagerNativeModuleFilename(profile, CPUSTRING, LIBSUFFIX, i, filename, sizeof(filename));
                     i++) {
                    void *lib = TryLoadGameLibraryFile(libdir, sub, filename);
                    if (lib)
                        return lib;
                }
            }
        }
    }

    return NULL;
}

static void ReportMismatchForFile(const fntech2_game_profile_t *active_profile,
                                  const fntech2_game_profile_t *candidate_profile,
                                  const char *path)
{
    if (os_access(path, F_OK) != 0)
        return;

    fntech2_binary_arch_t bin_arch = Com_ProbeBinaryArchitecture(path);
    if (bin_arch != FNTECH2_ARCH_UNKNOWN && !Com_BinaryArchMatchesHost(bin_arch, CPUSTRING)) {
        Com_EPrintf("Found module '%s' (%s), which cannot be loaded directly in this %s (%s) build of " PRODUCT ".\n",
                    path, Com_BinaryArchName(bin_arch), CPUSTRING, BUILDSTRING);
        return;
    }

    if (candidate_profile && active_profile && candidate_profile->module_abi != active_profile->module_abi) {
        Com_EPrintf("Found module '%s' belonging to profile '%s' while active profile is '%s'; cross-profile module fallback is disabled.\n",
                    path, candidate_profile->key, active_profile->key);
    } else if (active_profile &&
               !Com_GameManagerSupportsRetailNativeModule(active_profile, CPUSTRING, LIBSUFFIX)) {
        Com_EPrintf("Found retail module '%s' (%s), which cannot be loaded directly in this %s (%s) build of " PRODUCT ".\n",
                    path, active_profile->retail_win_arch, CPUSTRING, BUILDSTRING);
    }
}

static void ReportArchitectureMismatchHint(const fntech2_game_profile_t *profile,
                                           const char *libdir,
                                           const char *gamedir)
{
    if (!profile || !libdir || !libdir[0])
        return;

    char retail_path[MAX_OSPATH];
    const size_t count = Com_GameProfileCount();

    for (size_t i = 0; i < count; i++) {
        const fntech2_game_profile_t *cand = Com_GameProfileByIndex(i);
        if (!cand || !cand->retail_win_module || !cand->retail_win_module[0])
            continue;

        // Avoid reporting duplicates for profiles that share the same retail filename
        bool seen = false;
        for (size_t j = 0; j < i; j++) {
            const fntech2_game_profile_t *prev = Com_GameProfileByIndex(j);
            if (prev && prev->retail_win_module &&
                !Q_stricmp(prev->retail_win_module, cand->retail_win_module)) {
                seen = true;
                break;
            }
        }
        if (seen)
            continue;

        if (gamedir && gamedir[0]) {
            if (Q_concat(retail_path, sizeof(retail_path), libdir,
                         PATH_SEP_STRING, gamedir, PATH_SEP_STRING,
                         cand->retail_win_module) < sizeof(retail_path)) {
                ReportMismatchForFile(profile, cand, retail_path);
            }
        }
        if (profile->id == FNTECH2_PROFILE_Q2 ||
            profile->id == FNTECH2_PROFILE_Q2_DEMO ||
            profile->id == FNTECH2_PROFILE_Q2_TEST) {
            if (Q_concat(retail_path, sizeof(retail_path), libdir,
                         PATH_SEP_STRING, cand->retail_win_module) < sizeof(retail_path)) {
                ReportMismatchForFile(profile, cand, retail_path);
            }
        }
    }

    if ((profile->id == FNTECH2_PROFILE_AQTION || profile->id == FNTECH2_PROFILE_DDAY) &&
        gamedir && gamedir[0]) {
        const char *const multi_bins[] = {
            "gamex64.dll",
            "gamex86_64.real.dll",
            "gamex86.real.dll",
            "win64" PATH_SEP_STRING "gamex86_64.dll",
            "win32" PATH_SEP_STRING "gamex86.dll"
        };
        for (size_t k = 0; k < q_countof(multi_bins); k++) {
            if (Q_concat(retail_path, sizeof(retail_path), libdir,
                         PATH_SEP_STRING, gamedir, PATH_SEP_STRING,
                         multi_bins[k]) < sizeof(retail_path)) {
                ReportMismatchForFile(profile, profile, retail_path);
            }
        }
    }
}

void *GameDll_Load(void)
{
    void *gamelib = NULL;
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    const char *base_game = (profile && profile->base_game) ? profile->base_game : BASEGAME;

    // for debugging or `proxy' mods
    if (sys_forcegamelib->string[0])
        return LoadGameLibraryFrom(sys_forcegamelib->string);

    if (!profile) {
        profile = Com_GameProfileById(FNTECH2_PROFILE_Q2RE);
    }

    // try active mod dir first (when profile permits mods)
    if (fs_game->string[0] && profile->supports_mods) {
        if (sys_homedir->string[0])
            gamelib = LoadGameLibraryForProfile(profile, sys_homedir->string, fs_game->string);
        if (!gamelib)
            gamelib = LoadGameLibraryForProfile(profile, sys_libdir->string, fs_game->string);
        if (!gamelib && strcmp(sys_basedir->string, sys_libdir->string) != 0)
            gamelib = LoadGameLibraryForProfile(profile, sys_basedir->string, fs_game->string);
    }

    // then try base game directory
    if (!gamelib) {
        if (sys_homedir->string[0])
            gamelib = LoadGameLibraryForProfile(profile, sys_homedir->string, base_game);
        if (!gamelib)
            gamelib = LoadGameLibraryForProfile(profile, sys_libdir->string, base_game);
        if (!gamelib && strcmp(sys_basedir->string, sys_libdir->string) != 0)
            gamelib = LoadGameLibraryForProfile(profile, sys_basedir->string, base_game);
    }

    // Pre-3.20 Quake II releases (3.05..3.19 retail and demos) and the October
    // 1997 pre-release q2test ship gamex86.dll in the root install directory.
    // Check root strictly after mod dir and baseq2/ so 3.20 precedence wins.
    if (!gamelib && (profile->id == FNTECH2_PROFILE_Q2 ||
                     profile->id == FNTECH2_PROFILE_Q2_DEMO ||
                     profile->id == FNTECH2_PROFILE_Q2_TEST)) {
        if (sys_homedir->string[0])
            gamelib = LoadGameLibraryForProfile(profile, sys_homedir->string, NULL);
        if (!gamelib)
            gamelib = LoadGameLibraryForProfile(profile, sys_libdir->string, NULL);
        if (!gamelib && strcmp(sys_basedir->string, sys_libdir->string) != 0)
            gamelib = LoadGameLibraryForProfile(profile, sys_basedir->string, NULL);
    }

    if (!gamelib) {
        const char *search_dir = (fs_game->string[0] && profile->supports_mods) ? fs_game->string : base_game;
        ReportArchitectureMismatchHint(profile, sys_libdir->string, search_dir);
        if (strcmp(sys_basedir->string, sys_libdir->string) != 0)
            ReportArchitectureMismatchHint(profile, sys_basedir->string, search_dir);
    }

    return gamelib;
}
