/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "ufoai/ufoai_bridge.h"
#include "ufoai_platform.h"
#include "common/common.h"
#include "ports/system.h"

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#else
#include <dlfcn.h>
#include <fnmatch.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* fnTech2 host console print hook (inc/shared/shared.h: PRINT_ALL=0, PRINT_ERROR=4) */
extern "C" {
    void Com_LPrintf(int type, const char *fmt, ...);
}

namespace ufoai {

static bool g_initialized = false;
static bool g_dedicated = false;
static bool g_quit_requested = false;
static std::string g_basedir;
static std::string g_homedir;
static std::string g_last_dl_error;
static std::string g_locale = "en";
static std::chrono::steady_clock::time_point g_start_time = std::chrono::steady_clock::now();

bool Qcommon_IsDedicated() {
    return g_dedicated;
}

const char* UFOAI_GetBaseDir(void) {
    return g_basedir.c_str();
}

/* =========================================================================
 * System Services (ports/system.h)
 * ========================================================================= */

void Sys_Init(void) {
    g_start_time = std::chrono::steady_clock::now();
    sys_os = Cvar_Get("sys_os", BUILDSTRING_OS, CVAR_NOSET, "Operating system");
    sys_affinity = Cvar_Get("sys_affinity", "0", CVAR_ARCHIVE, "CPU affinity mask");
    sys_priority = Cvar_Get("sys_priority", "0", CVAR_ARCHIVE, "Process priority");
}

void Sys_NormPath(char* path) {
    if (!path) return;
    for (char* p = path; *p; ++p) {
        if (*p == '\\') *p = '/';
    }
}

void Sys_Sleep(int milliseconds) {
    if (milliseconds > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
    }
}

const char* Sys_GetCurrentUser(void) {
    static char user[128] = "player";
#if defined(_WIN32)
    DWORD sz = (DWORD)sizeof(user);
    if (!GetUserNameA(user, &sz) || !user[0]) {
        Q_strncpyz(user, "player", sizeof(user));
    }
#else
    const char* env = getenv("USER");
    if (env && *env) Q_strncpyz(user, env, sizeof(user));
#endif
    return user;
}

int Sys_Setenv(const char* name, const char* value) {
    if (!name || !*name) return -1;
#if defined(_WIN32)
    return _putenv_s(name, value ? value : "");
#else
    if (!value) return unsetenv(name);
    return setenv(name, value, 1);
#endif
}

void Sys_InitSignals(void) {
    /* Handled by fnTech2 host */
}

const char* Sys_SetLocale(const char* localeID) {
    if (localeID && *localeID) {
        g_locale = localeID;
    }
    return g_locale.c_str();
}

const char* Sys_GetLocale(void) {
    return g_locale.c_str();
}

const char* Sys_ConsoleInput(void) {
    return nullptr;
}

void Sys_ConsoleOutput(const char* string) {
    if (string && *string) {
        ::Com_LPrintf(0, "%s", string);
    }
}

void Sys_Error(const char* error, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, error);
    vsnprintf(buf, sizeof(buf), error, ap);
    va_end(ap);

    ::Com_LPrintf(4, "UFO:AI Error: %s\n", buf);
    throw comDrop_t();
}

void Sys_Quit(void) {
    g_quit_requested = true;
}

char* Sys_GetHomeDirectory(void) {
    static char buf[MAX_OSPATH];
    if (!g_homedir.empty()) {
        Q_strncpyz(buf, g_homedir.c_str(), sizeof(buf));
        Sys_NormPath(buf);
        return buf;
    }
    return nullptr;
}

void Sys_ConsoleShutdown(void) {}
void Sys_ConsoleInit(void) {}
void Sys_ShowConsole(bool /*show*/) {}

/* ---- Directory enumeration ---- */

static bool ufoai_wildcard_match(const char* pattern, const char* text) {
    const char* p = pattern;
    const char* t = text;
    const char* star_p = nullptr;
    const char* star_t = nullptr;
    while (*t) {
        if (*p == '?' || tolower((unsigned char)*p) == tolower((unsigned char)*t)) {
            ++p;
            ++t;
        } else if (*p == '*') {
            star_p = p++;
            star_t = t;
        } else if (star_p) {
            p = star_p + 1;
            t = ++star_t;
        } else {
            return false;
        }
    }
    while (*p == '*') ++p;
    return *p == '\0';
}

#if defined(_WIN32)
static HANDLE g_find_handle = INVALID_HANDLE_VALUE;
static char g_find_base[MAX_OSPATH];
static char g_find_path[MAX_OSPATH];

static bool win_attr_match(DWORD attrs, unsigned musthave, unsigned canthave) {
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) && (canthave & SFF_SUBDIR)) return false;
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) && (musthave & SFF_SUBDIR)) return false;
    if ((attrs & FILE_ATTRIBUTE_HIDDEN) && (canthave & SFF_HIDDEN)) return false;
    if (!(attrs & FILE_ATTRIBUTE_HIDDEN) && (musthave & SFF_HIDDEN)) return false;
    if ((attrs & FILE_ATTRIBUTE_SYSTEM) && (canthave & SFF_SYSTEM)) return false;
    if (!(attrs & FILE_ATTRIBUTE_SYSTEM) && (musthave & SFF_SYSTEM)) return false;
    if ((attrs & FILE_ATTRIBUTE_READONLY) && (canthave & SFF_RDONLY)) return false;
    if (!(attrs & FILE_ATTRIBUTE_READONLY) && (musthave & SFF_RDONLY)) return false;
    return true;
}

char* Sys_FindFirst(const char* path, unsigned musthave, unsigned canthave) {
    Sys_FindClose();
    if (!path || !*path) return nullptr;

    Com_FilePath(path, g_find_base, sizeof(g_find_base));
    WIN32_FIND_DATAA fd;
    g_find_handle = FindFirstFileA(path, &fd);
    if (g_find_handle == INVALID_HANDLE_VALUE) return nullptr;

    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        if (!win_attr_match(fd.dwFileAttributes, musthave, canthave))
            continue;
        if (g_find_base[0])
            Com_sprintf(g_find_path, sizeof(g_find_path), "%s/%s", g_find_base, fd.cFileName);
        else
            Q_strncpyz(g_find_path, fd.cFileName, sizeof(g_find_path));
        Sys_NormPath(g_find_path);
        return g_find_path;
    } while (FindNextFileA(g_find_handle, &fd));

    Sys_FindClose();
    return nullptr;
}

char* Sys_FindNext(unsigned musthave, unsigned canthave) {
    if (g_find_handle == INVALID_HANDLE_VALUE) return nullptr;
    WIN32_FIND_DATAA fd;
    while (FindNextFileA(g_find_handle, &fd)) {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        if (!win_attr_match(fd.dwFileAttributes, musthave, canthave))
            continue;
        if (g_find_base[0])
            Com_sprintf(g_find_path, sizeof(g_find_path), "%s/%s", g_find_base, fd.cFileName);
        else
            Q_strncpyz(g_find_path, fd.cFileName, sizeof(g_find_path));
        Sys_NormPath(g_find_path);
        return g_find_path;
    }
    return nullptr;
}

void Sys_FindClose(void) {
    if (g_find_handle != INVALID_HANDLE_VALUE) {
        FindClose(g_find_handle);
        g_find_handle = INVALID_HANDLE_VALUE;
    }
}
#else
static DIR* g_find_dir = nullptr;
static char g_find_base[MAX_OSPATH];
static char g_find_pattern[MAX_OSPATH];
static char g_find_path[MAX_OSPATH];

static bool posix_attr_match(const char* fullpath, const char* name, unsigned musthave, unsigned canthave) {
    struct stat st;
    if (stat(fullpath, &st) != 0) return false;
    bool is_dir = S_ISDIR(st.st_mode);
    bool is_hidden = (name[0] == '.');
    if (is_dir && (canthave & SFF_SUBDIR)) return false;
    if (!is_dir && (musthave & SFF_SUBDIR)) return false;
    if (is_hidden && (canthave & SFF_HIDDEN)) return false;
    if (!is_hidden && (musthave & SFF_HIDDEN)) return false;
    return true;
}

char* Sys_FindFirst(const char* path, unsigned musthave, unsigned canthave) {
    Sys_FindClose();
    if (!path || !*path) return nullptr;

    Com_FilePath(path, g_find_base, sizeof(g_find_base));
    const char* pat = Com_SkipPath(path);
    Q_strncpyz(g_find_pattern, (pat && *pat) ? pat : "*", sizeof(g_find_pattern));

    g_find_dir = opendir(g_find_base[0] ? g_find_base : ".");
    if (!g_find_dir) return nullptr;
    return Sys_FindNext(musthave, canthave);
}

char* Sys_FindNext(unsigned musthave, unsigned canthave) {
    if (!g_find_dir) return nullptr;
    struct dirent* d;
    while ((d = readdir(g_find_dir)) != nullptr) {
        if (strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0)
            continue;
        if (!ufoai_wildcard_match(g_find_pattern, d->d_name))
            continue;
        if (g_find_base[0])
            Com_sprintf(g_find_path, sizeof(g_find_path), "%s/%s", g_find_base, d->d_name);
        else
            Q_strncpyz(g_find_path, d->d_name, sizeof(g_find_path));
        if (!posix_attr_match(g_find_path, d->d_name, musthave, canthave))
            continue;
        return g_find_path;
    }
    return nullptr;
}

void Sys_FindClose(void) {
    if (g_find_dir) {
        closedir(g_find_dir);
        g_find_dir = nullptr;
    }
}
#endif

void Sys_ListFilteredFiles(const char* basedir, const char* subdirs, const char* filter, linkedList_t** list) {
    if (!basedir || !*basedir || !list) return;
    std::string search = basedir;
    if (subdirs && *subdirs) {
        search += "/";
        search += subdirs;
    }
    std::string wild = search + "/*";
#if defined(_WIN32)
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(wild.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        std::string rel = (subdirs && *subdirs)
            ? (std::string(subdirs) + "/" + fd.cFileName)
            : std::string(fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            Sys_ListFilteredFiles(basedir, rel.c_str(), filter, list);
        } else if (!filter || !*filter || Com_Filter(filter, rel.c_str())) {
            LIST_AddString(list, rel.c_str());
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR* dir = opendir(search.c_str());
    if (!dir) return;
    struct dirent* d;
    while ((d = readdir(dir)) != nullptr) {
        if (strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0)
            continue;
        std::string rel = (subdirs && *subdirs)
            ? (std::string(subdirs) + "/" + d->d_name)
            : std::string(d->d_name);
        std::string full = search + "/" + d->d_name;
        struct stat st;
        if (lstat(full.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            Sys_ListFilteredFiles(basedir, rel.c_str(), filter, list);
        } else if (S_ISREG(st.st_mode) && (!filter || !*filter || Com_Filter(filter, rel.c_str()))) {
            LIST_AddString(list, rel.c_str());
        }
    }
    closedir(dir);
#endif
}

void Sys_Mkdir(const char* path) {
    if (!path || !*path) return;
#if defined(_WIN32)
    _mkdir(path);
#else
    mkdir(path, 0755);
#endif
}

void Sys_Mkfifo(const char* /*ospath*/, struct qFILE_s* /*f*/) {
    /* Optional pipe command input not needed inside fnTech2 */
}

char* Sys_Cwd(void) {
    static char cwd[MAX_OSPATH];
    if (!g_basedir.empty()) {
        Q_strncpyz(cwd, g_basedir.c_str(), sizeof(cwd));
        Sys_NormPath(cwd);
        return cwd;
    }
#if defined(_WIN32)
    if (_getcwd(cwd, (int)sizeof(cwd) - 1)) {
        Sys_NormPath(cwd);
        return cwd;
    }
#else
    if (getcwd(cwd, sizeof(cwd) - 1)) {
        return cwd;
    }
#endif
    Q_strncpyz(cwd, ".", sizeof(cwd));
    return cwd;
}

void Sys_SetAffinityAndPriority(void) {}

int Sys_Milliseconds(void) {
    auto now = std::chrono::steady_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_start_time).count();
    return (int)(ms + 1);
}

void Sys_Backtrace(void) {}
void Sys_Breakpoint(void) {}
void Sys_OpenURL(const char* /*url*/) {}

/* =========================================================================
 * Dynamic Module Loader with Architecture Diagnostics (AGENTS.md Invariant 9)
 * ========================================================================= */

static std::string describe_module_arch(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return "";
    unsigned char hdr[64] = {0};
    size_t n = fread(hdr, 1, sizeof(hdr), f);
    if (n >= 64 && hdr[0] == 'M' && hdr[1] == 'Z') {
        uint32_t pe_off = (uint32_t)hdr[60] | ((uint32_t)hdr[61] << 8) |
                          ((uint32_t)hdr[62] << 16) | ((uint32_t)hdr[63] << 24);
        if (fseek(f, (long)pe_off, SEEK_SET) == 0) {
            unsigned char pe[6] = {0};
            if (fread(pe, 1, sizeof(pe), f) == sizeof(pe) &&
                pe[0] == 'P' && pe[1] == 'E' && pe[2] == 0 && pe[3] == 0) {
                uint16_t machine = (uint16_t)(pe[4] | (pe[5] << 8));
                fclose(f);
                if (machine == 0x014c) return "32-bit Windows x86 PE";
                if (machine == 0x8664) return "64-bit Windows x64 PE";
                if (machine == 0xaa64) return "64-bit Windows ARM64 PE";
                return "Windows PE (unknown machine)";
            }
        }
    } else if (n >= 20 && hdr[0] == 0x7f && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F') {
        uint8_t cls = hdr[4];
        fclose(f);
        return (cls == 1) ? "32-bit ELF" : (cls == 2 ? "64-bit ELF" : "ELF");
    }
    fclose(f);
    return "";
}

void* SDL_LoadObject(const char* sofile) {
    g_last_dl_error.clear();
    if (!sofile || !*sofile) {
        g_last_dl_error = "Empty module path";
        return nullptr;
    }

#if defined(_WIN32)
    std::string winpath = sofile;
    for (char& c : winpath) {
        if (c == '/') c = '\\';
    }
    HMODULE mod = LoadLibraryA(winpath.c_str());
    if (mod) return (void*)mod;

    DWORD err = GetLastError();
    std::string arch = describe_module_arch(winpath.c_str());
    if (!arch.empty()) {
#if defined(_M_X64) || defined(__x86_64__)
        const char* host_arch = "64-bit Windows x64";
#elif defined(_M_IX86) || defined(__i386__)
        const char* host_arch = "32-bit Windows x86";
#else
        const char* host_arch = BUILDSTRING_OS " " CPUSTRING;
#endif
        g_last_dl_error = std::string("Cannot load ") + sofile + " (" + arch +
            ") into " + host_arch + " fnTech2 (Win32 error " + std::to_string((unsigned long)err) +
            "). Use a matching architecture build (32-bit Win32 build for official UFO:AI 2.5 base/game.dll).";
        ::Com_LPrintf(4, "UFO:AI: %s\n", g_last_dl_error.c_str());
    } else {
        g_last_dl_error = std::string("LoadLibrary failed for ") + sofile +
            " (Win32 error " + std::to_string((unsigned long)err) + ")";
    }
    return nullptr;
#else
    void* mod = dlopen(sofile, RTLD_NOW | RTLD_LOCAL);
    if (mod) return mod;
    const char* e = dlerror();
    std::string arch = describe_module_arch(sofile);
    g_last_dl_error = e ? e : "dlopen failed";
    if (!arch.empty()) {
        g_last_dl_error += " [detected " + arch + "]";
        ::Com_LPrintf(4, "UFO:AI: %s\n", g_last_dl_error.c_str());
    }
    return nullptr;
#endif
}

void* SDL_LoadFunction(void* handle, const char* name) {
    g_last_dl_error.clear();
    if (!handle || !name) return nullptr;
#if defined(_WIN32)
    FARPROC proc = GetProcAddress((HMODULE)handle, name);
    if (!proc) {
        g_last_dl_error = std::string("Symbol not found: ") + name;
    }
    return (void*)(uintptr_t)proc;
#else
    void* sym = dlsym(handle, name);
    if (!sym) {
        const char* e = dlerror();
        g_last_dl_error = e ? e : (std::string("Symbol not found: ") + name);
    }
    return sym;
#endif
}

void SDL_UnloadObject(void* handle) {
    if (!handle) return;
#if defined(_WIN32)
    FreeLibrary((HMODULE)handle);
#else
    dlclose(handle);
#endif
}

const char* SDL_GetError() {
    return g_last_dl_error.c_str();
}

const char* SDL_getenv(const char* name) {
    return name ? getenv(name) : nullptr;
}

} // namespace ufoai

/* =========================================================================
 * Public C Bridge (inc/ufoai/ufoai_bridge.h)
 * ========================================================================= */

extern "C" {

bool UFOAI_Init(bool dedicated, const char *basedir, const char *homedir,
                int argc, char **argv) {
    if (ufoai::g_initialized) return true;

    ufoai::g_dedicated = dedicated;
    ufoai::g_quit_requested = false;
    ufoai::g_basedir = (basedir && *basedir) ? basedir : ".";
    for (char& c : ufoai::g_basedir) if (c == '\\') c = '/';
    ufoai::g_homedir = (homedir && *homedir) ? homedir : "";
    for (char& c : ufoai::g_homedir) if (c == '\\') c = '/';

    /* Forward only UFO:AI-relevant +set/+seta cvar overrides at init time.
     * Action commands (+map, +wait, +screenshot, +quit, +connect, etc.) are
     * executed in timeline order by fnTech2's Com_AddLateCommands(), which
     * forwards UFO:AI commands cleanly to UFOAI_ExecuteCommand(). */
    std::vector<std::string> filtered_storage;
    std::vector<char*> filtered_argv;
    filtered_storage.push_back(argc > 0 && argv && argv[0] ? argv[0] : "fntech2");
    for (int i = 1; i < argc && argv; ++i) {
        if (!argv[i]) continue;
        if ((strcmp(argv[i], "+set") == 0 || strcmp(argv[i], "+seta") == 0) && i + 2 < argc && argv[i + 1] && argv[i + 2]) {
            const char* k = argv[i + 1];
            if (strcmp(k, "com_gameProfile") == 0 || strcmp(k, "basedir") == 0 ||
                strcmp(k, "homedir") == 0 || strcmp(k, "vid_fullscreen") == 0 ||
                strcmp(k, "r_renderer") == 0 || strcmp(k, "vid_geometry") == 0 ||
                strcmp(k, "s_enable") == 0 || strcmp(k, "cl_async") == 0 ||
                strcmp(k, "vid_driver") == 0 || strcmp(k, "r_vsync") == 0 ||
                strcmp(k, "logfile") == 0 || strcmp(k, "logfile_name") == 0 ||
                strcmp(k, "logfile_flush") == 0 || strcmp(k, "dedicated") == 0) {
                i += 2;
                continue;
            }
            filtered_storage.push_back(argv[i]);
            filtered_storage.push_back(argv[i + 1]);
            filtered_storage.push_back(argv[i + 2]);
            i += 2;
            continue;
        }
    }
    for (auto& s : filtered_storage) filtered_argv.push_back(&s[0]);

    try {
        ufoai::Qcommon_Init((int)filtered_argv.size(), filtered_argv.data());
        ufoai::g_initialized = true;
        return true;
    } catch (const ufoai::comDrop_t&) {
        ::Com_LPrintf(4, "UFO:AI initialization failed.\n");
        ufoai::g_initialized = false;
        return false;
    } catch (const std::exception& ex) {
        ::Com_LPrintf(4, "UFO:AI initialization exception: %s\n", ex.what());
        ufoai::g_initialized = false;
        return false;
    }
}

void UFOAI_Shutdown(void) {
    if (!ufoai::g_initialized) return;
    ufoai::g_initialized = false;
    try {
        ufoai::SV_Shutdown("Server shutdown.", false);
        ufoai::SV_Clear();
        ufoai::CL_Shutdown();
        ufoai::Qcommon_Shutdown();
    } catch (...) {
    }
}

bool UFOAI_Frame(int /*msec*/) {
    if (!ufoai::g_initialized || ufoai::g_quit_requested) return false;
    try {
        ufoai::Qcommon_FrameStep();
    } catch (const ufoai::comDrop_t&) {
        /* Recoverable drop (disconnect / map error) */
    } catch (...) {
        ::Com_LPrintf(4, "UFO:AI frame exception caught.\n");
    }
    return !ufoai::g_quit_requested;
}

void UFOAI_RenderFrame(void) {
    if (!ufoai::g_initialized || ufoai::g_dedicated) return;
    try {
        ufoai::CL_Bridge_RenderFrame();
    } catch (...) {
    }
}

void UFOAI_OnVideoModeChanged(int width, int height) {
    if (!ufoai::g_initialized || ufoai::g_dedicated) return;
    try {
        ufoai::CL_Bridge_OnVideoModeChanged(width, height);
    } catch (...) {
    }
}

void UFOAI_OnRendererRestart(bool shutdown_only) {
    if (!ufoai::g_initialized || ufoai::g_dedicated) return;
    try {
        ufoai::CL_Bridge_OnRendererRestart(shutdown_only);
    } catch (...) {
    }
}

void UFOAI_KeyEvent(int fntech2_key, bool down, unsigned time_ms) {
    if (!ufoai::g_initialized || ufoai::g_dedicated) return;
    try {
        ufoai::CL_Bridge_KeyEvent(fntech2_key, down, time_ms);
    } catch (...) {
    }
}

void UFOAI_CharEvent(int unicode_char) {
    if (!ufoai::g_initialized || ufoai::g_dedicated) return;
    try {
        ufoai::CL_Bridge_CharEvent(unicode_char);
    } catch (...) {
    }
}

void UFOAI_MouseMove(int abs_x, int abs_y, int rel_x, int rel_y) {
    if (!ufoai::g_initialized || ufoai::g_dedicated) return;
    try {
        ufoai::CL_Bridge_MouseMove(abs_x, abs_y, rel_x, rel_y);
    } catch (...) {
    }
}

void UFOAI_MouseWheel(int dx, int dy) {
    if (!ufoai::g_initialized || ufoai::g_dedicated) return;
    try {
        ufoai::CL_Bridge_MouseWheel(dx, dy);
    } catch (...) {
    }
}

void UFOAI_ExecuteCommand(const char *cmd) {
    if (!ufoai::g_initialized || !cmd || !*cmd) return;
    try {
        ufoai::Cbuf_AddText("%s\n", cmd);
        ufoai::Cbuf_Execute();
    } catch (...) {
    }
}

bool UFOAI_WantsCursorVisible(void) {
    if (!ufoai::g_initialized || ufoai::g_dedicated) return false;
    return ufoai::CL_Bridge_WantsCursorVisible();
}

bool UFOAI_IsInitialized(void) {
    return ufoai::g_initialized;
}

bool UFOAI_QuitRequested(void) {
    return ufoai::g_quit_requested;
}

} // extern "C"
