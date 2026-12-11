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

    Sys_LoadLibrary(path, NULL, &gamelib);
    if (!gamelib)
        Com_EPrintf("Failed to load game library: %s\n", Com_GetLastError());
    else
        Com_Printf("Loaded game library from %s\n", path);

    return gamelib;
}

static void *TryLoadGameLibraryFile(const char *libdir, const char *gamedir, const char *filename)
{
    char path[MAX_OSPATH];

    if (Q_concat(path, sizeof(path), libdir,
                 PATH_SEP_STRING, gamedir, PATH_SEP_STRING,
                 filename) >= sizeof(path)) {
        Com_EPrintf("Game library path length exceeded\n");
        return NULL;
    }

    if (os_access(path, X_OK)) {
        Com_DPrintf("Can't access %s: %s\n", path, strerror(errno));
        return NULL;
    }

    return LoadGameLibraryFrom(path);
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

    return NULL;
}

static void ReportArchitectureMismatchHint(const fntech2_game_profile_t *profile,
                                           const char *libdir,
                                           const char *gamedir)
{
    if (!profile || !profile->retail_win_module || !libdir || !libdir[0] || !gamedir || !gamedir[0])
        return;

    char retail_path[MAX_OSPATH];
    if (Q_concat(retail_path, sizeof(retail_path), libdir,
                 PATH_SEP_STRING, gamedir, PATH_SEP_STRING,
                 profile->retail_win_module) >= sizeof(retail_path))
        return;

    if (os_access(retail_path, F_OK) == 0 &&
        !Com_GameManagerSupportsRetailNativeModule(profile, CPUSTRING, LIBSUFFIX)) {
        Com_EPrintf("Found retail module '%s' (%s), which cannot be loaded directly in this %s (%s) build of " PRODUCT ".\n",
                    retail_path, profile->retail_win_arch, CPUSTRING, BUILDSTRING);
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
    if (fs_game->string[0]) {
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

    if (!gamelib) {
        const char *search_dir = fs_game->string[0] ? fs_game->string : base_game;
        ReportArchitectureMismatchHint(profile, sys_libdir->string, search_dir);
        if (strcmp(sys_basedir->string, sys_libdir->string) != 0)
            ReportArchitectureMismatchHint(profile, sys_basedir->string, search_dir);
    }

    return gamelib;
}
