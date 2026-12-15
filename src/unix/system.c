/*
Copyright (C) 1997-2001 Id Software, Inc.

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
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_icon.h"
#include "common/game_profile.h"
#include "common/steam.h"
#if USE_REF
#include "client/video.h"
#endif
#include "system/system.h"
#include "tty.h"

#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/mman.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#if HAVE_MALLOC_H && defined(__GLIBC__)
#include <malloc.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#if USE_MEMORY_TRACES && HAVE_BACKTRACE
#include <execinfo.h>
#endif

#if USE_SDL
#include <SDL3/SDL.h>
#endif

#if USE_CLIENT
#include <pthread.h>
static pthread_t main_thread;
#endif

cvar_t  *sys_basedir;
cvar_t  *sys_libdir;
cvar_t  *sys_homedir;

#if USE_SYSCON
extern cvar_t   *console_prefix;
#endif

static volatile sig_atomic_t terminate;
static volatile sig_atomic_t flush_logs;

/*
===============================================================================

GENERAL ROUTINES

===============================================================================
*/

void Sys_DebugBreak(void)
{
    raise(SIGTRAP);
}

#if USE_CLIENT
bool Sys_IsMainThread(void)
{
    return pthread_equal(main_thread, pthread_self());
}
#endif

bool Sys_IsHeadlessSession(void)
{
#if defined(__APPLE__)
    const char *ssh = getenv("SSH_CONNECTION");
    if (ssh && ssh[0]) {
        const char *disp = getenv("DISPLAY");
        if (!disp || !disp[0])
            return true;
    }
    return false;
#else
    const char *disp = getenv("DISPLAY");
    const char *wl   = getenv("WAYLAND_DISPLAY");
    if ((!disp || !disp[0]) && (!wl || !wl[0]))
        return true;
    return false;
#endif
}

bool Sys_GetProcessAvailableVirtualBytes(uint64_t *avail_va, uint64_t *total_va)
{
    uint64_t total = (sizeof(void *) == 4) ? (3ULL * 1024ULL * 1024ULL * 1024ULL)
                                           : (128ULL * 1024ULL * 1024ULL * 1024ULL);
    uint64_t used = 0;

    FILE *fp = fopen("/proc/self/status", "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            unsigned long long kb = 0;
            if (sscanf(line, "VmSize: %llu kB", &kb) == 1) {
                used = (uint64_t)kb * 1024ULL;
                break;
            }
        }
        fclose(fp);
    }

    if (total_va)
        *total_va = total;
    if (avail_va)
        *avail_va = (total > used) ? (total - used) : 0;
    return true;
}

#if USE_SYSCON
void Sys_ApplyConsoleTheme(void)
{
    if (!isatty(STDOUT_FILENO))
        return;

    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    char title[128];
    Com_GameIcon_FormatWindowTitle(profile, FNTECH2_ICON_MODE_BUILTIN, COM_DEDICATED,
                                   title, sizeof(title));
    Sys_SetConsoleTitle(title);

    if (!getenv("NO_COLOR")) {
        fntech2_console_theme_t theme;
        Com_GameIcon_GetProfileTheme(profile, &theme);
        fprintf(stdout, "\033[38;2;%u;%u;%um[%s]\033[0m\n",
                (unsigned)theme.accent_rgb[0],
                (unsigned)theme.accent_rgb[1],
                (unsigned)theme.accent_rgb[2],
                title);
        fflush(stdout);
    }
}
#endif

bool Sys_GetExecutableDir(char *out, size_t size)
{
    if (!out || size == 0)
        return false;
    out[0] = '\0';

    char raw[PATH_MAX];
    char resolved[PATH_MAX];
    const char *exe_path = NULL;

#if defined(__APPLE__)
    uint32_t raw_size = (uint32_t)sizeof(raw);
    if (_NSGetExecutablePath(raw, &raw_size) != 0)
        return false;
    if (realpath(raw, resolved))
        exe_path = resolved;
    else
        exe_path = raw;
#else
    ssize_t len = readlink("/proc/self/exe", raw, sizeof(raw) - 1);
#if defined(__FreeBSD__)
    if (len <= 0)
        len = readlink("/proc/curproc/file", raw, sizeof(raw) - 1);
#endif
    if (len <= 0)
        return false;
    raw[len] = '\0';
    if (realpath(raw, resolved))
        exe_path = resolved;
    else
        exe_path = raw;
#endif

    if (Q_strlcpy(out, exe_path, size) >= size) {
        out[0] = '\0';
        return false;
    }

    char *slash = strrchr(out, '/');
    if (!slash) {
        out[0] = '\0';
        return false;
    }
    if (slash == out)
        out[1] = '\0';
    else
        *slash = '\0';
    return true;
}

static bool env_flag_enabled(const char *name)
{
    const char *val = getenv(name);
    if (!val || !val[0])
        return false;
    return !strcmp(val, "1") || !Q_stricmp(val, "true") || !Q_stricmp(val, "yes");
}

bool Sys_IsSteamDeck(void)
{
    static int cached = -1;
    if (cached >= 0)
        return cached != 0;

    bool is_deck = false;
    if (env_flag_enabled("SteamDeck") || env_flag_enabled("STEAM_GAMEPADUI"))
        is_deck = true;

    if (!is_deck) {
        const char *gamescope = getenv("GAMESCOPE_WAYLAND_DISPLAY");
        if (gamescope && gamescope[0])
            is_deck = true;
    }
    if (!is_deck) {
        const char *gamescope = getenv("GAMESCOPE_XWAYLAND_DISPLAY");
        if (gamescope && gamescope[0])
            is_deck = true;
    }

#if defined(__linux__)
    if (!is_deck) {
        static const char *const dmi_paths[] = {
            "/sys/devices/virtual/dmi/id/product_name",
            "/sys/devices/virtual/dmi/id/board_name",
        };
        for (size_t i = 0; i < q_countof(dmi_paths); i++) {
            FILE *fp = fopen(dmi_paths[i], "r");
            if (!fp)
                continue;
            char buf[64];
            size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
            fclose(fp);
            buf[n] = '\0';
            if (strstr(buf, "Jupiter") || strstr(buf, "Galileo") || strstr(buf, "Steam Deck")) {
                is_deck = true;
                break;
            }
        }
    }
#endif

    cached = is_deck ? 1 : 0;
    return is_deck;
}

bool Sys_IsSteamOSGamingMode(void)
{
    if (env_flag_enabled("STEAM_GAMEPADUI"))
        return true;
    const char *gamescope = getenv("GAMESCOPE_WAYLAND_DISPLAY");
    if (gamescope && gamescope[0])
        return true;
    gamescope = getenv("GAMESCOPE_XWAYLAND_DISPLAY");
    if (gamescope && gamescope[0])
        return true;
    return false;
}

#if !defined(__APPLE__)
static bool sys_read_xdg_user_dir(const char *key, char *out, size_t size)
{
    if (!key || !out || size == 0)
        return false;
    out[0] = '\0';

    const char *home = getenv("HOME");
    if (!home || !home[0])
        return false;

    const char *env_val = getenv(key);
    if (env_val && env_val[0] == '/')
        return Q_strlcpy(out, env_val, size) < size;

    char cfg_path[MAX_OSPATH];
    const char *xdg_cfg = getenv("XDG_CONFIG_HOME");
    if (xdg_cfg && xdg_cfg[0] == '/') {
        if (Q_snprintf(cfg_path, sizeof(cfg_path), "%s/user-dirs.dirs", xdg_cfg) >= sizeof(cfg_path))
            return false;
    } else {
        if (Q_snprintf(cfg_path, sizeof(cfg_path), "%s/.config/user-dirs.dirs", home) >= sizeof(cfg_path))
            return false;
    }

    FILE *fp = fopen(cfg_path, "r");
    if (!fp)
        return false;

    size_t key_len = strlen(key);
    char line[512];
    bool found = false;
    while (fgets(line, sizeof(line), fp)) {
        const char *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        if (strncmp(p, key, key_len) != 0 || p[key_len] != '=')
            continue;
        p += key_len + 1;
        if (*p == '"')
            p++;
        const char *end = p;
        while (*end && *end != '"' && *end != '\r' && *end != '\n')
            end++;
        if (end <= p)
            break;
        size_t len = (size_t)(end - p);
        if (len >= 5 && strncmp(p, "$HOME", 5) == 0) {
            if (Q_snprintf(out, size, "%s%.*s", home, (int)(len - 5), p + 5) < size)
                found = true;
        } else if (p[0] == '/') {
            if (Q_snprintf(out, size, "%.*s", (int)len, p) < size)
                found = true;
        }
        break;
    }
    fclose(fp);
    return found;
}
#endif

bool Sys_GetCacheDir(char *out, size_t size)
{
    if (!out || size == 0)
        return false;
    out[0] = '\0';
    const char *home = getenv("HOME");
#if defined(__APPLE__)
    if (!home || !home[0])
        return false;
    return Q_snprintf(out, size, "%s/Library/Caches/fnTech2", home) < size;
#else
    const char *xdg = getenv("XDG_CACHE_HOME");
    if (xdg && xdg[0] == '/')
        return Q_snprintf(out, size, "%s/fntech2", xdg) < size;
    if (!home || !home[0])
        return false;
    return Q_snprintf(out, size, "%s/.cache/fntech2", home) < size;
#endif
}

bool Sys_GetPicturesDir(char *out, size_t size)
{
    if (!out || size == 0)
        return false;
    out[0] = '\0';
    const char *home = getenv("HOME");
#if defined(__APPLE__)
    if (!home || !home[0])
        return false;
    return Q_snprintf(out, size, "%s/Pictures/fnTech2", home) < size;
#else
    char base[MAX_OSPATH];
    if (sys_read_xdg_user_dir("XDG_PICTURES_DIR", base, sizeof(base)))
        return Q_snprintf(out, size, "%s/fnTech2", base) < size;
    if (!home || !home[0])
        return false;
    return Q_snprintf(out, size, "%s/Pictures/fnTech2", home) < size;
#endif
}

bool Sys_GetVideosDir(char *out, size_t size)
{
    if (!out || size == 0)
        return false;
    out[0] = '\0';
    const char *home = getenv("HOME");
#if defined(__APPLE__)
    if (!home || !home[0])
        return false;
    return Q_snprintf(out, size, "%s/Movies/fnTech2", home) < size;
#else
    char base[MAX_OSPATH];
    if (sys_read_xdg_user_dir("XDG_VIDEOS_DIR", base, sizeof(base)))
        return Q_snprintf(out, size, "%s/fnTech2", base) < size;
    if (!home || !home[0])
        return false;
    return Q_snprintf(out, size, "%s/Videos/fnTech2", home) < size;
#endif
}

bool Sys_OpenFolderInFileManager(const char *path, char *err_buf, size_t err_size)
{
    if (err_buf && err_size > 0)
        err_buf[0] = '\0';

#if !USE_CLIENT
    (void)path;
    if (err_buf && err_size > 0)
        Q_strlcpy(err_buf, "File manager commands are disabled on dedicated servers.", err_size);
    return false;
#else
    if (COM_DEDICATED) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "File manager commands are disabled on dedicated servers.", err_size);
        return false;
    }
    if (Sys_IsSteamOSGamingMode()) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "File manager commands are disabled in SteamOS Gaming Mode.", err_size);
        return false;
    }
    if (Sys_IsHeadlessSession()) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "File manager commands are disabled in headless mode.", err_size);
        return false;
    }
    if (!path || path[0] != '/' || strstr(path, "..")) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "Refused invalid folder path.", err_size);
        return false;
    }

    struct stat st;
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "Target path does not exist or is not a directory.", err_size);
        return false;
    }

    pid_t pid = fork();
    if (pid < 0) {
        if (err_buf && err_size > 0)
            Q_strlcpy(err_buf, "fork() failed opening file manager.", err_size);
        return false;
    }
    if (pid == 0) {
        /* Double-fork so the launcher helper is reparented to PID 1 and never leaves zombies. */
        pid_t gpid = fork();
        if (gpid != 0)
            _exit(0);
        long max_fd = sysconf(_SC_OPEN_MAX);
        if (max_fd < 0 || max_fd > 4096)
            max_fd = 1024;
        for (int fd = 3; fd < (int)max_fd; fd++)
            close(fd);
#if defined(__APPLE__)
        execlp("open", "open", path, (char *)NULL);
#else
        execlp("xdg-open", "xdg-open", path, (char *)NULL);
#endif
        _exit(127);
    }
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
        ;
    return true;
#endif
}

void Sys_ReleaseFreeHeapMemory(void)
{
#if HAVE_MALLOC_H && defined(__GLIBC__)
    (void)malloc_trim(0);
#endif
}

unsigned Sys_Milliseconds(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000UL + ts.tv_nsec / 1000000UL;
}

uint64_t Sys_Microseconds(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

/*
=================
Sys_Quit

This function never returns.
=================
*/
void Sys_Quit(void)
{
    tty_shutdown_input();
#if USE_SDL
    SDL_Quit();
#endif
    exit(EXIT_SUCCESS);
}

#define SYS_SITE_CFG    "/etc/default/q2pro"

void Sys_AddDefaultConfig(void)
{
    FILE *fp;
    size_t len;

    fp = fopen(SYS_SITE_CFG, "r");
    if (!fp) {
        return;
    }

    len = fread(cmd_buffer.text, 1, cmd_buffer.maxsize - 1, fp);
    fclose(fp);

    cmd_buffer.text[len] = 0;
    cmd_buffer.cursize = COM_Compress(cmd_buffer.text);
    if (cmd_buffer.cursize) {
        Com_Printf("Execing %s\n", SYS_SITE_CFG);
        Cbuf_Execute(&cmd_buffer);
    }
}

void Sys_Sleep(int msec)
{
    struct timespec req = {
        .tv_sec = msec / 1000,
        .tv_nsec = (msec % 1000) * 1000000
    };
    nanosleep(&req, NULL);
}

static inline void sys_cpu_relax(void)
{
#if defined(__i386__) || defined(__x86_64__)
    __asm__ __volatile__("pause" ::: "memory");
#elif defined(__aarch64__) || defined(__arm__)
    __asm__ __volatile__("yield" ::: "memory");
#endif
}

void Sys_SleepCoarseMicroseconds(uint64_t usec)
{
    if (usec == 0)
        return;

    struct timespec req = {
        .tv_sec = (time_t)(usec / 1000000ULL),
        .tv_nsec = (long)((usec % 1000000ULL) * 1000ULL)
    };
    nanosleep(&req, NULL);
}

void Sys_SleepMicroseconds(uint64_t usec)
{
    if (usec == 0)
        return;

    const uint64_t now = Sys_Microseconds();
    const uint64_t deadline = now + usec;
    const uint64_t spin_margin_usec = 250ULL;
    if (usec > spin_margin_usec) {
        const uint64_t sleep_usec = usec - spin_margin_usec;
        struct timespec req = {
            .tv_sec = (time_t)(sleep_usec / 1000000ULL),
            .tv_nsec = (long)((sleep_usec % 1000000ULL) * 1000ULL)
        };
        nanosleep(&req, NULL);
    }

    while (Sys_Microseconds() < deadline) {
        sys_cpu_relax();
    }
}

const char *Sys_ErrorString(int err)
{
    return strerror(err);
}

#if USE_AC_CLIENT
bool Sys_GetAntiCheatAPI(void)
{
    Sys_Sleep(1500);
    return false;
}
#endif

bool Sys_SetNonBlock(int fd, bool nb)
{
    int ret = fcntl(fd, F_GETFL, 0);
    if (ret == -1)
        return false;
    if ((bool)(ret & O_NONBLOCK) == nb)
        return true;
    return fcntl(fd, F_SETFL, ret ^ O_NONBLOCK) == 0;
}

static void usr1_handler(int signum)
{
    flush_logs = true;
}

static void term_handler(int signum)
{
    terminate = signum;
}

/*
=================
Sys_Init
=================
*/
void Sys_Init(void)
{
    const char *homedir;

    signal(SIGTERM, term_handler);
    signal(SIGINT, term_handler);
    signal(SIGTTIN, SIG_IGN);
    signal(SIGTTOU, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, term_handler);
    signal(SIGUSR1, usr1_handler);

    // basedir <path>
    // allows the game to run from outside the data tree
    sys_basedir = Cvar_Get("basedir", DATADIR, CVAR_NOSET);

    // homedir <path>
    // specifies per-user writable directory for demos, screenshots, etc
    if (HOMEDIR[0] == '~') {
        char *s = getenv("HOME");
        if (s && strlen(s) >= MAX_OSPATH - MAX_QPATH)
            Sys_Error("HOME path too long");
        if (s && *s) {
            homedir = va("%s%s", s, &HOMEDIR[1]);
        } else {
            homedir = "";
        }
    } else {
        homedir = HOMEDIR;
    }

    sys_homedir = Cvar_Get("homedir", homedir, CVAR_NOSET);
    sys_libdir = Cvar_Get("libdir", LIBDIR, CVAR_NOSET);

    if (Sys_IsSteamDeck())
        Com_DPrintf("Steam Deck / Gamescope session detected.\n");

    tty_init_input();
}

/*
=================
Sys_Error
=================
*/
void Sys_Error(const char *error, ...)
{
    va_list     argptr;
    char        text[MAXERRORMSG];
    const char  *pre = "";

    tty_shutdown_input();

#if USE_REF
    if (vid && vid->fatal_shutdown)
        vid->fatal_shutdown();
#endif

    va_start(argptr, error);
    Q_vsnprintf(text, sizeof(text), error, argptr);
    va_end(argptr);

#if USE_SYSCON
    if (console_prefix && !strncmp(console_prefix->string, "<?>", 3))
        pre = "<3>";
#endif

    fprintf(stderr,
            "%s********************\n"
            "%sFATAL: %s\n"
            "%s********************\n", pre, pre, text, pre);
    exit(EXIT_FAILURE);
}

/*
========================================================================

DLL LOADING

========================================================================
*/

/*
=================
Sys_FreeLibrary
=================
*/
void Sys_FreeLibrary(void *handle)
{
    if (handle && dlclose(handle)) {
        Com_Error(ERR_FATAL, "dlclose failed on %p: %s", handle, dlerror());
    }
}

/*
=================
Sys_LoadLibrary
=================
*/
void *Sys_LoadLibrary(const char *path, const char *sym, void **handle)
{
    void    *module, *entry;

    *handle = NULL;

    dlerror();
    module = dlopen(path, RTLD_LAZY);
    if (!module) {
        Com_SetLastError(dlerror());
        return NULL;
    }

    if (sym) {
        dlerror();
        entry = dlsym(module, sym);
        if (!entry) {
            Com_SetLastError(dlerror());
            dlclose(module);
            return NULL;
        }
    } else {
        entry = NULL;
    }

    *handle = module;
    return entry;
}

void *Sys_GetProcAddress(void *handle, const char *sym)
{
    void    *entry;

    dlerror();
    entry = dlsym(handle, sym);
    if (!entry)
        Com_SetLastError(dlerror());

    return entry;
}

#if USE_MEMORY_TRACES
void Sys_BackTrace(void **output, size_t count, size_t offset)
{
#if HAVE_BACKTRACE
    if (!output || count == 0)
        return;
    int num_entries = backtrace(output, (int)min(count, (size_t)INT_MAX));
    if (num_entries <= 0)
        return;
    if (offset > 0) {
        size_t clamped_offset = min(offset, (size_t)num_entries);
        size_t move_entries = (size_t)num_entries - clamped_offset;
        if (move_entries > 0)
            memmove(output, output + clamped_offset, sizeof(void *) * move_entries);
        memset(output + move_entries, 0, sizeof(void *) * ((size_t)num_entries - move_entries));
    }
#endif
}
#endif


/*
===============================================================================

MISC

===============================================================================
*/

/*
=================
Sys_ListFiles_r
=================
*/
void Sys_ListFiles_r(listfiles_t *list, const char *path, int depth)
{
    struct dirent *ent;
    DIR *dir;
    struct stat st;
    char fullpath[MAX_OSPATH];
    char *name;
    void *info;

    if (list->count >= MAX_LISTED_FILES) {
        return;
    }

    if ((dir = opendir(path)) == NULL) {
        return;
    }

    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') {
            continue; // ignore dotfiles
        }

        if (Q_concat(fullpath, sizeof(fullpath), path, "/",
                     ent->d_name) >= sizeof(fullpath)) {
            continue;
        }

        st.st_mode = 0;

#ifdef _DIRENT_HAVE_D_TYPE
        // try to avoid stat() if possible
        if (!(list->flags & FS_SEARCH_EXTRAINFO)
            && ent->d_type != DT_UNKNOWN
            && ent->d_type != DT_LNK) {
            st.st_mode = DTTOIF(ent->d_type);
        }
#endif

        if (st.st_mode == 0 && stat(fullpath, &st) == -1) {
            continue;
        }

        // pattern search implies recursive search
        if ((list->flags & (FS_SEARCH_BYFILTER | FS_SEARCH_RECURSIVE))
            && S_ISDIR(st.st_mode) && depth < MAX_LISTED_DEPTH) {
            Sys_ListFiles_r(list, fullpath, depth + 1);

            // re-check count
            if (list->count >= MAX_LISTED_FILES) {
                break;
            }
        }

        // check type
        if (list->flags & FS_SEARCH_DIRSONLY) {
            if (!S_ISDIR(st.st_mode)) {
                continue;
            }
        } else {
            if (!S_ISREG(st.st_mode)) {
                continue;
            }
        }

        // check filter
        if (list->filter) {
            if (list->flags & FS_SEARCH_BYFILTER) {
                if (!FS_WildCmp(list->filter, fullpath + list->baselen)) {
                    continue;
                }
            } else {
                if (!FS_ExtCmp(list->filter, ent->d_name)) {
                    continue;
                }
            }
        }

        // skip path
        name = fullpath + list->baselen;

        // strip extension
        if (list->flags & FS_SEARCH_STRIPEXT) {
            *COM_FileExtension(name) = 0;

            if (!*name) {
                continue;
            }
        }

        // copy info off
        if (list->flags & FS_SEARCH_EXTRAINFO) {
            info = FS_CopyInfo(name, st.st_size, st.st_ctime, st.st_mtime);
        } else {
            info = FS_CopyString(name);
        }

        list->files = FS_ReallocList(list->files, list->count + 1);
        list->files[list->count++] = info;

        if (list->count >= MAX_LISTED_FILES) {
            break;
        }
    }

    closedir(dir);
}

/*
========================================================================

STEAM INSTALL

========================================================================
*/

static bool check_steam_dir_candidate(const char *candidate, char *out_dir, size_t out_dir_length)
{
    if (!candidate || !candidate[0])
        return false;

    Com_DPrintf("Looking for Steam in %s\n", candidate);

    Q_STATBUF st;
    if (os_stat(candidate, &st) == -1)
        return false;

    if (!Q_ISDIR(st.st_mode))
        return false;

    Q_strlcpy(out_dir, candidate, out_dir_length);
    return true;
}

bool Steam_GetInstallationPath(char *out_dir, size_t out_dir_length)
{
    if (!out_dir || out_dir_length == 0)
        return false;

    static const char *const env_vars[] = {
        "STEAM_DIR",
        "STEAM_HOME",
    };
    for (size_t i = 0; i < q_countof(env_vars); i++) {
        const char *env_path = getenv(env_vars[i]);
        if (check_steam_dir_candidate(env_path, out_dir, out_dir_length))
            return true;
    }

    const char *home = getenv("HOME");
    if (!home || !home[0])
        return false;

    static const char *const rel_paths[] = {
#if defined(__APPLE__)
        "Library/Application Support/Steam",
#else
        ".local/share/Steam",                              // Steam Deck & modern Linux native Steam
        ".steam/steam",                                    // classic native Steam symlink
        ".steam/root",                                     // legacy Steam root symlink
        ".var/app/com.valvesoftware.Steam/data/Steam",     // Flatpak Steam
        "snap/steam/common/.local/share/Steam",            // Snap Steam
#endif
    };

    char candidate[MAX_OSPATH];
    for (size_t i = 0; i < q_countof(rel_paths); i++) {
        if (Q_snprintf(candidate, sizeof(candidate), "%s/%s", home, rel_paths[i]) >= sizeof(candidate))
            continue;
        if (check_steam_dir_candidate(candidate, out_dir, out_dir_length))
            return true;
    }

    return false;
}

/*
========================================================================

GAME PATH DETECTION

========================================================================
*/

#if defined(DEFAULT_PREFIX)

static const char* check_paths_classic[] = {
    DEFAULT_PREFIX "/share/fntech2",
    "/app/share/fntech2",
    DEFAULT_PREFIX "/share/q2pro",
    // TODO: consider other default data locations
    NULL
    };
static const char* check_paths_rr[] = {
    DEFAULT_PREFIX "/share/fntech2",
    "/app/share/fntech2",
    DEFAULT_PREFIX "/share/q2repro",
    NULL
    };

static bool find_system_installation_path(rerelease_mode_t rr_mode, char *out_dir, size_t out_dir_length)
{
    const char** check_paths = rr_mode == RERELEASE_MODE_YES ? check_paths_rr : check_paths_classic;

    while(*check_paths)
    {
        const char* path = *check_paths++;
        Com_DPrintf("Checking for installation: %s\n", path);

        Q_STATBUF st;

        if (os_stat(path, &st) == -1)
            continue;

        if (Q_ISDIR(st.st_mode))
        {
            Q_strlcpy(out_dir, path, out_dir_length);
            return true;
        }
    }

    return false;
}
#endif

const sys_getinstalledgamepath_func_t gamepath_funcs[] = {
    &Steam_FindQuake2Path,
#if defined(DEFAULT_PREFIX)
    &find_system_installation_path,
#endif
    NULL
};


/*
=================
main
=================
*/
int main(int argc, char **argv)
{
    if (argc > 1) {
        if (!strcmp(argv[1], "-v") || !strcmp(argv[1], "--version")) {
            fprintf(stderr, "%s\n", com_version_string);
            return EXIT_SUCCESS;
        }
        if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
            fprintf(stderr, "Usage: %s [+command arguments] [...]\n", argv[0]);
            return EXIT_SUCCESS;
        }
    }

    if (!getuid() || !geteuid()) {
        fprintf(stderr, "You can not run " PRODUCT " as superuser "
                "for security reasons!\n");
        return EXIT_FAILURE;
    }

#if USE_CLIENT
    main_thread = pthread_self();
#endif

    Qcommon_Init(argc, argv);

    while (!terminate) {
        if (flush_logs) {
            Com_FlushLogs();
            flush_logs = false;
        }
        Qcommon_Frame();
    }

    Com_Printf("%s\n", strsignal(terminate));
    Com_Quit(NULL, ERR_DISCONNECT);

    return EXIT_FAILURE; // never gets here
}
