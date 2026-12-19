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
#include "common/q2_expansions.h"
#include "common/h2_quake2_shim.h"
#include "system/system.h"
#include "common/common.h"

#include <errno.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wctype.h>
#else
#include <unistd.h>
#endif

extern cvar_t   *fs_game;

#if defined(_WIN32) && (defined(_M_IX86) || defined(__i386__))
static void *q2_reserved_base_2000;
static void *q2_reserved_base_1000;
#endif

void GameDll_ReserveClassicPreferredBases(void)
{
#if defined(_WIN32) && (defined(_M_IX86) || defined(__i386__))
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    if (!profile ||
        (profile->id != FNTECH2_PROFILE_Q2 &&
         profile->id != FNTECH2_PROFILE_Q2_DEMO &&
         profile->id != FNTECH2_PROFILE_Q2_TEST)) {
        return;
    }

    /*
     * Retail 1997-1998 non-ASLR Win32 gamex86.dll builds use fixed preferred
     * bases (0x20000000 for baseq2/rogue/ctf/q2test/zaero, 0x10000000 for
     * xatrix) and serialize raw function pointer offsets in classic saves.
     * Reserving those virtual ranges before GPU/Vulkan ICD and OpenAL drivers
     * load prevents relocation so bidirectional retail saves work on both
     * OpenGL and Vulkan.
     */
    if (!q2_reserved_base_2000) {
        q2_reserved_base_2000 = VirtualAlloc((LPVOID)(uintptr_t)0x20000000u,
                                             0x200000u,
                                             MEM_RESERVE,
                                             PAGE_NOACCESS);
        if (q2_reserved_base_2000) {
            Com_DPrintf("Reserved classic Q2 preferred DLL base at %p (2 MiB)\n",
                        q2_reserved_base_2000);
        }
    }
    if (!q2_reserved_base_1000) {
        q2_reserved_base_1000 = VirtualAlloc((LPVOID)(uintptr_t)0x10000000u,
                                             0x100000u,
                                             MEM_RESERVE,
                                             PAGE_NOACCESS);
        if (q2_reserved_base_1000) {
            Com_DPrintf("Reserved classic Q2 preferred DLL base at %p (1 MiB)\n",
                        q2_reserved_base_1000);
        }
    }
#endif
}

void GameDll_ReleaseClassicPreferredBases(void)
{
#if defined(_WIN32) && (defined(_M_IX86) || defined(__i386__))
    if (q2_reserved_base_2000) {
        VirtualFree(q2_reserved_base_2000, 0, MEM_RELEASE);
        q2_reserved_base_2000 = NULL;
    }
    if (q2_reserved_base_1000) {
        VirtualFree(q2_reserved_base_1000, 0, MEM_RELEASE);
        q2_reserved_base_1000 = NULL;
    }
#endif
}

#if defined(_WIN32)
static wchar_t  gamedll_saved_cwd[MAX_OSPATH];
#else
static char     gamedll_saved_cwd[MAX_OSPATH];
#endif
static int      gamedll_cwd_depth;
static bool     gamedll_cwd_changed;

#if defined(_WIN32)
static bool gamedll_paths_equal_w(const wchar_t *a, const wchar_t *b)
{
    size_t la = wcslen(a);
    size_t lb = wcslen(b);

    while (la > 1 && (a[la - 1] == L'\\' || a[la - 1] == L'/'))
        la--;
    while (lb > 1 && (b[lb - 1] == L'\\' || b[lb - 1] == L'/'))
        lb--;
    if (la != lb)
        return false;
    for (size_t i = 0; i < la; i++) {
        wchar_t ca = a[i] == L'/' ? L'\\' : towlower(a[i]);
        wchar_t cb = b[i] == L'/' ? L'\\' : towlower(b[i]);
        if (ca != cb)
            return false;
    }
    return true;
}
#endif

bool GameDll_PushBasedirCwd(void)
{
    if (!sys_basedir || !sys_basedir->string[0])
        return false;

    if (gamedll_cwd_depth == 0) {
        gamedll_cwd_changed = false;
#if defined(_WIN32)
        DWORD len = GetCurrentDirectoryW(q_countof(gamedll_saved_cwd), gamedll_saved_cwd);
        if (len == 0 || len >= q_countof(gamedll_saved_cwd)) {
            gamedll_saved_cwd[0] = L'\0';
            return false;
        }
        wchar_t target_w[MAX_OSPATH];
        int wlen = MultiByteToWideChar(CP_UTF8, 0, sys_basedir->string, -1,
                                       target_w, q_countof(target_w));
        if (wlen <= 0) {
            gamedll_saved_cwd[0] = L'\0';
            return false;
        }
        if (!gamedll_paths_equal_w(gamedll_saved_cwd, target_w)) {
            if (!SetCurrentDirectoryW(target_w)) {
                gamedll_saved_cwd[0] = L'\0';
                return false;
            }
            gamedll_cwd_changed = true;
        }
#else
        if (!getcwd(gamedll_saved_cwd, sizeof(gamedll_saved_cwd))) {
            gamedll_saved_cwd[0] = '\0';
            return false;
        }
        if (strcmp(gamedll_saved_cwd, sys_basedir->string) != 0) {
            if (chdir(sys_basedir->string) != 0) {
                gamedll_saved_cwd[0] = '\0';
                return false;
            }
            gamedll_cwd_changed = true;
        }
#endif
    }

    gamedll_cwd_depth++;
    return true;
}

void GameDll_PopBasedirCwd(bool pushed)
{
    if (!pushed || gamedll_cwd_depth <= 0)
        return;

    gamedll_cwd_depth--;
    if (gamedll_cwd_depth == 0) {
        if (gamedll_cwd_changed && gamedll_saved_cwd[0]) {
#if defined(_WIN32)
            (void)SetCurrentDirectoryW(gamedll_saved_cwd);
#else
            if (chdir(gamedll_saved_cwd) != 0) {
                /* best effort restore */
            }
#endif
        }
        gamedll_saved_cwd[0] = 0;
        gamedll_cwd_changed = false;
    }
}

void GameDll_RestoreBasedirCwdAll(void)
{
    if (gamedll_cwd_depth > 0 && gamedll_cwd_changed && gamedll_saved_cwd[0]) {
#if defined(_WIN32)
        (void)SetCurrentDirectoryW(gamedll_saved_cwd);
#else
        if (chdir(gamedll_saved_cwd) != 0) {
            /* best effort restore */
        }
#endif
    }
    gamedll_saved_cwd[0] = 0;
    gamedll_cwd_changed = false;
    gamedll_cwd_depth = 0;
}

int GameDll_GetBasedirCwdDepth(void)
{
    return gamedll_cwd_depth;
}

static struct {
    int  profile_id;
    char fs_game[MAX_QPATH];
    char basedir[MAX_OSPATH];
    char homedir[MAX_OSPATH];
    char gamelibpath[MAX_OSPATH];
    char resolved_path[MAX_OSPATH];
    bool valid;
} gamelib_cache;

static void *LoadGameLibraryFrom(const char *path)
{
    void *gamelib;

    fntech2_binary_arch_t bin_arch = Com_ProbeBinaryArchitecture(path);
    if (bin_arch != FNTECH2_ARCH_UNKNOWN && !Com_BinaryArchMatchesHost(bin_arch, CPUSTRING)) {
        Com_EPrintf("Cannot load game library '%s': binary targets %s, which is incompatible with this %s (%s) build of " PRODUCT ".\n",
                    path, Com_BinaryArchName(bin_arch), CPUSTRING, BUILDSTRING);
        return NULL;
    }

    GameDll_ReleaseClassicPreferredBases();
    Sys_LoadLibrary(path, NULL, &gamelib);
    if (!gamelib)
        Com_EPrintf("Failed to load game library: %s\n", Com_GetLastError());
    else {
        Com_Printf("Loaded game library from %s\n", path);
        Com_DPrintf("Game library base address: %p\n", gamelib);
        Q_strlcpy(gamelib_cache.resolved_path, path, sizeof(gamelib_cache.resolved_path));
    }

    return gamelib;
}

static void *TryLoadGameLibraryPath(const char *path)
{
    Q_STATBUF st;
    if (os_stat(path, &st) != 0 || !Q_ISREG(st.st_mode)) {
        Com_DPrintf("Can't access %s: %s\n", path, strerror(errno));
        return NULL;
    }

#ifdef _WIN32
    if (os_access(path, R_OK)) {
        Com_DPrintf("Can't access %s: %s\n", path, strerror(errno));
        return NULL;
    }
#else
    // Distro-installed .so/.dylib game modules (e.g. /usr/lib/yamagi-quake2/)
    // are commonly 0644 (readable, not +x), so check R_OK rather than X_OK.
    if (os_access(path, R_OK)) {
        Com_DPrintf("Can't access %s: %s\n", path, strerror(errno));
        return NULL;
    }
#endif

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
        if (!cand || !cand->retail_win_module || !cand->retail_win_module[0] ||
            !Q_stricmp(cand->retail_win_module, "builtin"))
            continue;

        // Avoid reporting duplicates for profiles that share the same retail filename.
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

        // When multiple profiles share the same retail module filename (e.g. gamex86.dll),
        // attribute it to the active profile rather than whichever profile appeared first
        // in the catalog so architecture mismatches aren't misreported as cross-profile errors.
        const fntech2_game_profile_t *owner =
            (profile->retail_win_module && !Q_stricmp(profile->retail_win_module, cand->retail_win_module))
                ? profile
                : cand;

        if (gamedir && gamedir[0]) {
            if (Q_concat(retail_path, sizeof(retail_path), libdir,
                         PATH_SEP_STRING, gamedir, PATH_SEP_STRING,
                         cand->retail_win_module) < sizeof(retail_path)) {
                ReportMismatchForFile(profile, owner, retail_path);
            }
        }
        if (profile->id == FNTECH2_PROFILE_Q2 ||
            profile->id == FNTECH2_PROFILE_Q2_DEMO ||
            profile->id == FNTECH2_PROFILE_Q2_TEST ||
            profile->id == FNTECH2_PROFILE_SIN) {
            if (Q_concat(retail_path, sizeof(retail_path), libdir,
                         PATH_SEP_STRING, cand->retail_win_module) < sizeof(retail_path)) {
                ReportMismatchForFile(profile, owner, retail_path);
            }
        }
    }

    if (profile->module_abi == FNTECH2_MODULE_ABI_CLASSIC_V3 &&
        gamedir && gamedir[0]) {
        static const char *const kmq2_bins[] = {
            "kmq2gamex86.dll",
            "kmq2gamex64.dll",
            "kmq2gamex86_64.dll",
            "kmq2gamei386.so",
            "kmq2gamex86_64.so",
            "kmq2game.dylib"
        };
        for (size_t k = 0; k < q_countof(kmq2_bins); k++) {
            if (Q_concat(retail_path, sizeof(retail_path), libdir,
                         PATH_SEP_STRING, gamedir, PATH_SEP_STRING,
                         kmq2_bins[k]) < sizeof(retail_path) &&
                os_access(retail_path, F_OK) == 0) {
                Com_EPrintf("Found KMQuake2 module '%s', which uses the KMQuake2 game ABI and cannot be loaded under classic Quake II profile '%s'. "
                            "Launch with +set com_gameProfile kmq2 to run KMQuake2/Lazarus modules, or install a classic Quake II API v3 module.\n",
                            retail_path, profile->key);
            }
        }
    }

    if (profile->module_abi == FNTECH2_MODULE_ABI_KMQ2 &&
        gamedir && gamedir[0]) {
        static const char *const classic_bins[] = {
            "gamex86.dll",
            "gamex86_64.dll",
            "gamex64.dll",
            "game.so",
            "gamex86_64.so",
            "game.dylib"
        };
        for (size_t k = 0; k < q_countof(classic_bins); k++) {
            if (Q_concat(retail_path, sizeof(retail_path), libdir,
                         PATH_SEP_STRING, gamedir, PATH_SEP_STRING,
                         classic_bins[k]) < sizeof(retail_path) &&
                os_access(retail_path, F_OK) == 0) {
                Com_EPrintf("Found classic Quake II module '%s' under KMQuake2 profile '%s'. "
                            "Launch with +set com_gameProfile q2 for classic modules, or supply a matching kmq2game* module.\n",
                            retail_path, profile->key);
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

#define MAX_GAMELIB_ROOTS 32

typedef struct {
    char paths[MAX_GAMELIB_ROOTS][MAX_OSPATH];
    size_t count;
} gamelib_roots_t;

static void AddGameLibRoot(gamelib_roots_t *roots, const char *dir)
{
    if (!roots || !dir || !dir[0] || roots->count >= MAX_GAMELIB_ROOTS)
        return;

    char clean[MAX_OSPATH];
    if (Q_strlcpy(clean, dir, sizeof(clean)) >= sizeof(clean))
        return;

    size_t len = strlen(clean);
    while (len > 1 && (clean[len - 1] == '/' || clean[len - 1] == '\\')) {
#ifdef _WIN32
        if (len == 3 && clean[1] == ':')
            break;
#endif
        clean[--len] = '\0';
    }

    for (size_t i = 0; i < roots->count; i++) {
#ifdef _WIN32
        if (!Q_stricmp(roots->paths[i], clean))
            return;
#else
        if (!strcmp(roots->paths[i], clean))
            return;
#endif
    }

    Q_strlcpy(roots->paths[roots->count], clean, sizeof(roots->paths[roots->count]));
    roots->count++;
}

static void AddGameLibPathList(gamelib_roots_t *roots, const char *path_list, const char *suffix)
{
    if (!roots || !path_list || !path_list[0])
        return;

#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif

    const char *p = path_list;
    while (*p) {
        const char *end = strchr(p, sep);
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > 0 && len < MAX_OSPATH) {
            char entry[MAX_OSPATH];
            memcpy(entry, p, len);
            entry[len] = '\0';
            if (suffix && suffix[0]) {
                char joined[MAX_OSPATH];
                if (Q_concat(joined, sizeof(joined), entry, PATH_SEP_STRING, suffix) < sizeof(joined))
                    AddGameLibRoot(roots, joined);
            } else {
                AddGameLibRoot(roots, entry);
            }
        }
        if (!end)
            break;
        p = end + 1;
    }
}

static void CollectGameLibRoots(const fntech2_game_profile_t *profile, gamelib_roots_t *roots)
{
    memset(roots, 0, sizeof(*roots));

    if (sys_homedir && sys_homedir->string[0])
        AddGameLibRoot(roots, sys_homedir->string);

    if (sys_gamelibpath && sys_gamelibpath->string[0])
        AddGameLibPathList(roots, sys_gamelibpath->string, NULL);

    AddGameLibPathList(roots, getenv("FNTECH2_GAMELIB_DIR"), NULL);

    if (sys_libdir && sys_libdir->string[0])
        AddGameLibRoot(roots, sys_libdir->string);

    char exe_dir[MAX_OSPATH];
    if (Sys_GetExecutableDir(exe_dir, sizeof(exe_dir))) {
        AddGameLibRoot(roots, exe_dir);
        char mod_dir[MAX_OSPATH];
        if (Q_concat(mod_dir, sizeof(mod_dir), exe_dir, PATH_SEP_STRING, "modules") < sizeof(mod_dir))
            AddGameLibRoot(roots, mod_dir);
#if defined(__APPLE__)
        static const char *const bundle_subdirs[] = {
            "../Frameworks",
            "../PlugIns",
            "../Resources",
            "../Resources/modules",
        };
        for (size_t i = 0; i < q_countof(bundle_subdirs); i++) {
            char joined[MAX_OSPATH];
            if (Q_concat(joined, sizeof(joined), exe_dir, "/", bundle_subdirs[i]) < sizeof(joined))
                AddGameLibRoot(roots, joined);
        }
#endif
    }

    if (sys_basedir && sys_basedir->string[0])
        AddGameLibRoot(roots, sys_basedir->string);

#ifdef _WIN32
    const char *local_app = getenv("LOCALAPPDATA");
    if (local_app && local_app[0]) {
        char joined[MAX_OSPATH];
        if (Q_concat(joined, sizeof(joined), local_app, "\\fnTech2\\modules") < sizeof(joined))
            AddGameLibRoot(roots, joined);
    }
#else
    const char *xdg_data_home = getenv("XDG_DATA_HOME");
    if (xdg_data_home && xdg_data_home[0]) {
        char joined[MAX_OSPATH];
        if (Q_concat(joined, sizeof(joined), xdg_data_home, "/fntech2/modules") < sizeof(joined))
            AddGameLibRoot(roots, joined);
        if (Q_concat(joined, sizeof(joined), xdg_data_home, "/fntech2") < sizeof(joined))
            AddGameLibRoot(roots, joined);
    } else {
        const char *home = getenv("HOME");
        if (home && home[0]) {
            char joined[MAX_OSPATH];
#if defined(__APPLE__)
            if (Q_concat(joined, sizeof(joined), home, "/Library/Application Support/fnTech2/modules") < sizeof(joined))
                AddGameLibRoot(roots, joined);
            if (Q_concat(joined, sizeof(joined), home, "/Library/Application Support/fnTech2") < sizeof(joined))
                AddGameLibRoot(roots, joined);
#endif
            if (Q_concat(joined, sizeof(joined), home, "/.local/share/fntech2/modules") < sizeof(joined))
                AddGameLibRoot(roots, joined);
            if (Q_concat(joined, sizeof(joined), home, "/.local/share/fntech2") < sizeof(joined))
                AddGameLibRoot(roots, joined);
        }
    }

    AddGameLibPathList(roots, getenv("XDG_DATA_DIRS"), "fntech2");

#if defined(__APPLE__)
    AddGameLibRoot(roots, "/opt/homebrew/lib/fntech2");
    AddGameLibRoot(roots, "/usr/local/lib/fntech2");
    if (profile && profile->module_abi == FNTECH2_MODULE_ABI_CLASSIC_V3) {
        AddGameLibRoot(roots, "/opt/homebrew/lib/yamagi-quake2");
        AddGameLibRoot(roots, "/usr/local/lib/yamagi-quake2");
    }
#else
    AddGameLibRoot(roots, "/app/lib/fntech2");
    AddGameLibRoot(roots, "/usr/local/lib/fntech2");
    AddGameLibRoot(roots, "/usr/lib/fntech2");
    AddGameLibRoot(roots, "/usr/lib64/fntech2");
#if defined(__x86_64__)
    AddGameLibRoot(roots, "/usr/lib/x86_64-linux-gnu/fntech2");
#elif defined(__aarch64__)
    AddGameLibRoot(roots, "/usr/lib/aarch64-linux-gnu/fntech2");
#elif defined(__i386__)
    AddGameLibRoot(roots, "/usr/lib/i386-linux-gnu/fntech2");
#endif

    // Classic Quake II distro packages (e.g. Debian/Ubuntu/Arch yamagi-quake2)
    // install ABI-v3 classic game.so modules under /usr/lib/**/yamagi-quake2/.
    // Limit this fallback strictly to classic Q2 profiles so cross-profile
    // module confusion cannot occur.
    if (profile && profile->module_abi == FNTECH2_MODULE_ABI_CLASSIC_V3) {
        AddGameLibRoot(roots, "/app/lib/yamagi-quake2");
#if defined(__x86_64__)
        AddGameLibRoot(roots, "/usr/lib/x86_64-linux-gnu/yamagi-quake2");
#elif defined(__aarch64__)
        AddGameLibRoot(roots, "/usr/lib/aarch64-linux-gnu/yamagi-quake2");
#elif defined(__i386__)
        AddGameLibRoot(roots, "/usr/lib/i386-linux-gnu/yamagi-quake2");
#endif
        AddGameLibRoot(roots, "/usr/lib/yamagi-quake2");
        AddGameLibRoot(roots, "/usr/lib64/yamagi-quake2");
        AddGameLibRoot(roots, "/usr/local/lib/yamagi-quake2");
    }
#endif
#endif
}

void *GameDll_Load(void)
{
    void *gamelib = NULL;
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    const char *base_game = (profile && profile->base_game) ? profile->base_game : BASEGAME;

    // for debugging or `proxy' mods
    if (Com_GameIsHeretic2())
        H2_PrepareNativeModuleHost(sys_basedir ? sys_basedir->string : "");

    if (sys_forcegamelib->string[0])
        return LoadGameLibraryFrom(sys_forcegamelib->string);

    if (!profile) {
        profile = Com_GameProfileById(FNTECH2_PROFILE_Q2RE);
    }

    const char *cur_game = (fs_game && fs_game->string[0]) ? fs_game->string : "";
    const char *cur_base = (sys_basedir && sys_basedir->string[0]) ? sys_basedir->string : "";
    const char *cur_home = (sys_homedir && sys_homedir->string[0]) ? sys_homedir->string : "";
    const char *cur_lib  = (sys_gamelibpath && sys_gamelibpath->string[0]) ? sys_gamelibpath->string : "";

    /* Fast path on repeat map/game reloads: reuse the last verified module path
     * for the exact same (profile, fs_game, search roots) tuple. */
    if (gamelib_cache.valid &&
        gamelib_cache.profile_id == (int)profile->id &&
        !strcmp(gamelib_cache.fs_game, cur_game) &&
        !strcmp(gamelib_cache.basedir, cur_base) &&
        !strcmp(gamelib_cache.homedir, cur_home) &&
        !strcmp(gamelib_cache.gamelibpath, cur_lib) &&
        gamelib_cache.resolved_path[0]) {
        gamelib = TryLoadGameLibraryPath(gamelib_cache.resolved_path);
        if (gamelib)
            return gamelib;
        gamelib_cache.valid = false;
    }

    gamelib_cache.valid = false;
    gamelib_cache.resolved_path[0] = '\0';

    gamelib_roots_t roots;
    CollectGameLibRoots(profile, &roots);

    // try active mod dir first (when profile permits mods)
    if (fs_game->string[0] && profile->supports_mods) {
        for (size_t i = 0; i < roots.count && !gamelib; i++)
            gamelib = LoadGameLibraryForProfile(profile, roots.paths[i], fs_game->string);
        if (!gamelib) {
            // If the active mod directory ships an incompatible-arch or KMQuake2-ABI
            // module, warn clearly before falling back to base_game (whereas data-only
            // expansions like Juggernaut cleanly inherit baseq2's game library).
            for (size_t i = 0; i < roots.count; i++)
                ReportArchitectureMismatchHint(profile, roots.paths[i], fs_game->string);
        }
    }

    // then try base game directory
    for (size_t i = 0; i < roots.count && !gamelib; i++)
        gamelib = LoadGameLibraryForProfile(profile, roots.paths[i], base_game);

    // Pre-3.20 Quake II releases (3.05..3.19 retail and demos) and the October
    // 1997 pre-release q2test ship gamex86.dll in the root install directory.
    // Check root strictly after mod dir and baseq2/ so 3.20 precedence wins.
    if (!gamelib && (profile->id == FNTECH2_PROFILE_Q2 ||
                     profile->id == FNTECH2_PROFILE_Q2_DEMO ||
                     profile->id == FNTECH2_PROFILE_Q2_TEST ||
                     profile->id == FNTECH2_PROFILE_SIN)) {
        for (size_t i = 0; i < roots.count && !gamelib; i++)
            gamelib = LoadGameLibraryForProfile(profile, roots.paths[i], NULL);
    }

    if (!gamelib) {
        const char *search_dir = (fs_game->string[0] && profile->supports_mods) ? fs_game->string : base_game;
        for (size_t i = 0; i < roots.count; i++)
            ReportArchitectureMismatchHint(profile, roots.paths[i], search_dir);
#ifndef _WIN32
        if (profile->id == FNTECH2_PROFILE_Q2 || profile->id == FNTECH2_PROFILE_Q2RE) {
            Com_Printf("Hint: Install or build a native %s (%s) companion game library for '%s' "
                       "(see BUILD.md) and place it in homedir, libdir, or set +set sys_gamelibpath / "
                       "FNTECH2_GAMELIB_DIR.\n",
                       CPUSTRING, LIBSUFFIX, search_dir);
        }
#endif
    } else if (gamelib_cache.resolved_path[0]) {
        gamelib_cache.profile_id = (int)profile->id;
        Q_strlcpy(gamelib_cache.fs_game, cur_game, sizeof(gamelib_cache.fs_game));
        Q_strlcpy(gamelib_cache.basedir, cur_base, sizeof(gamelib_cache.basedir));
        Q_strlcpy(gamelib_cache.homedir, cur_home, sizeof(gamelib_cache.homedir));
        Q_strlcpy(gamelib_cache.gamelibpath, cur_lib, sizeof(gamelib_cache.gamelibpath));
        gamelib_cache.valid = true;
    }

    return gamelib;
}
