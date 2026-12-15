/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "common/storage.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <sys/stat.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifndef FNTECH2_STORAGE_TEST_ONLY
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "system/system.h"
#if USE_SDL && USE_CLIENT
#include <SDL3/SDL.h>
#include "shared/atomic.h"
#endif
#endif

static void storage_norm_copy(char *dst, size_t dst_size, const char *src)
{
    if (!dst || dst_size == 0)
        return;
    dst[0] = '\0';
    if (!src || !src[0])
        return;

    size_t len = Q_strlcpy(dst, src, dst_size);
    if (len >= dst_size)
        len = dst_size - 1;

    for (size_t i = 0; i < len; ++i) {
        if (dst[i] == '\\')
            dst[i] = '/';
    }

    /* Collapse duplicate interior slashes (keep leading // for UNC if present) */
    size_t w = 0;
    for (size_t r = 0; r < len; ++r) {
        if (dst[r] == '/' && w > 0 && dst[w - 1] == '/' && !(r == 1 && dst[0] == '/'))
            continue;
        dst[w++] = dst[r];
    }
    dst[w] = '\0';
    len = w;

    /* Strip trailing slashes except root '/' or 'X:/' */
    while (len > 1 && dst[len - 1] == '/') {
        if (len == 3 && isalpha((unsigned char)dst[0]) && dst[1] == ':')
            break;
        dst[--len] = '\0';
    }
}

static bool storage_path_equals(const char *a, const char *b)
{
    if (!a || !b)
        return false;
    char na[MAX_OSPATH], nb[MAX_OSPATH];
    storage_norm_copy(na, sizeof(na), a);
    storage_norm_copy(nb, sizeof(nb), b);
    if (!na[0] || !nb[0])
        return false;
#ifdef _WIN32
    return Q_stricmp(na, nb) == 0;
#else
    return strcmp(na, nb) == 0;
#endif
}

/* True if parent is equal to or strictly an ancestor of child */
static bool storage_is_same_or_ancestor(const char *parent, const char *child)
{
    if (!parent || !child)
        return false;
    char np[MAX_OSPATH], nc[MAX_OSPATH];
    storage_norm_copy(np, sizeof(np), parent);
    storage_norm_copy(nc, sizeof(nc), child);
    size_t plen = strlen(np);
    size_t clen = strlen(nc);
    if (plen == 0 || clen == 0 || plen > clen)
        return false;
#ifdef _WIN32
    if (Q_strncasecmp(np, nc, plen) != 0)
        return false;
#else
    if (strncmp(np, nc, plen) != 0)
        return false;
#endif
    if (clen == plen)
        return true;
    if (np[plen - 1] == '/')
        return true;
    return nc[plen] == '/';
}

static void storage_join(char *out, size_t out_size, const char *base, const char *sub)
{
    char nb[MAX_OSPATH];
    storage_norm_copy(nb, sizeof(nb), base);
    if (!nb[0]) {
        storage_norm_copy(out, out_size, sub ? sub : "");
        return;
    }
    if (!sub || !sub[0]) {
        Q_strlcpy(out, nb, out_size);
        return;
    }
    while (*sub == '/' || *sub == '\\')
        sub++;
    if (!*sub) {
        Q_strlcpy(out, nb, out_size);
        return;
    }
    char joined[MAX_OSPATH];
    if (nb[strlen(nb) - 1] == '/')
        Q_snprintf(joined, sizeof(joined), "%s%s", nb, sub);
    else
        Q_snprintf(joined, sizeof(joined), "%s/%s", nb, sub);
    storage_norm_copy(out, out_size, joined);
}

bool FS_Storage_ValidateCustomPath(const char *path)
{
    if (!path || !path[0])
        return false;

    size_t len = strlen(path);
    if (len >= MAX_OSPATH - 16)
        return false;

    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)path[i];
        if (c < 32 || c == '"' || c == '*' || c == '?' || c == '<' || c == '>' || c == '|')
            return false;
    }

    /* Check path segments for traversal '..' */
    const char *p = path;
    while (*p) {
        while (*p == '/' || *p == '\\')
            p++;
        const char *seg = p;
        while (*p && *p != '/' && *p != '\\')
            p++;
        size_t slen = (size_t)(p - seg);
        if (slen == 2 && seg[0] == '.' && seg[1] == '.')
            return false;
    }

    /* Must be an absolute path on the host OS */
    bool is_abs = false;
    if (path[0] == '/' || path[0] == '\\') {
        is_abs = true;
    } else if (len >= 3 && isalpha((unsigned char)path[0]) && path[1] == ':' &&
               (path[2] == '/' || path[2] == '\\')) {
        is_abs = true;
    }
    if (!is_abs)
        return false;

    /* Reject bare filesystem root ('/' or 'C:/') as custom cache/media path */
    char norm[MAX_OSPATH];
    storage_norm_copy(norm, sizeof(norm), path);
    if (strcmp(norm, "/") == 0)
        return false;
    if (strlen(norm) == 3 && isalpha((unsigned char)norm[0]) && norm[1] == ':' && norm[2] == '/')
        return false;

    return true;
}

void FS_Storage_ResolvePaths(const fs_storage_inputs_t *in, fs_storage_paths_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    if (!in)
        return;

    if (in->portable && !in->explicit_homedir)
        out->mode = FS_STORAGE_MODE_PORTABLE;
    else if (in->explicit_homedir)
        out->mode = FS_STORAGE_MODE_ISOLATED_HOMEDIR;
    else
        out->mode = FS_STORAGE_MODE_NORMAL;

    char home[MAX_OSPATH], gamedir[MAX_OSPATH], exe_dir[MAX_OSPATH];
    storage_norm_copy(home, sizeof(home), in->homedir[0] ? in->homedir : in->gamedir);
    storage_norm_copy(gamedir, sizeof(gamedir), in->gamedir[0] ? in->gamedir : home);
    storage_norm_copy(exe_dir, sizeof(exe_dir), in->exe_dir);

    Q_strlcpy(out->folders[FS_FOLDER_HOME], home, MAX_OSPATH);
    storage_join(out->folders[FS_FOLDER_SAVES], MAX_OSPATH, gamedir, "save");
    Q_strlcpy(out->folders[FS_FOLDER_CONFIGS], gamedir, MAX_OSPATH);
    storage_join(out->folders[FS_FOLDER_DEMOS], MAX_OSPATH, gamedir, "demos");
    storage_join(out->folders[FS_FOLDER_LOGS], MAX_OSPATH, gamedir, "logs");
    storage_join(out->folders[FS_FOLDER_CRASHES], MAX_OSPATH, home, "crashes");

    /* Cache path resolution */
    if (in->fs_cachepath[0] && Q_stricmp(in->fs_cachepath, "system") != 0 &&
        Q_stricmp(in->fs_cachepath, "auto") != 0 &&
        FS_Storage_ValidateCustomPath(in->fs_cachepath)) {
        storage_norm_copy(out->folders[FS_FOLDER_CACHE], MAX_OSPATH, in->fs_cachepath);
    } else if (out->mode == FS_STORAGE_MODE_ISOLATED_HOMEDIR) {
        storage_join(out->folders[FS_FOLDER_CACHE], MAX_OSPATH, home, "cache");
    } else if (out->mode == FS_STORAGE_MODE_PORTABLE) {
        storage_join(out->folders[FS_FOLDER_CACHE], MAX_OSPATH,
                     exe_dir[0] ? exe_dir : home, "user/cache");
    } else if (in->os_cache_root[0]) {
        storage_norm_copy(out->folders[FS_FOLDER_CACHE], MAX_OSPATH, in->os_cache_root);
    } else {
        storage_join(out->folders[FS_FOLDER_CACHE], MAX_OSPATH, home, "cache");
    }

    /* Screenshots path resolution */
    if (in->fs_screenshot_path[0] && Q_stricmp(in->fs_screenshot_path, "homedir") != 0 &&
        Q_stricmp(in->fs_screenshot_path, "system") != 0 &&
        FS_Storage_ValidateCustomPath(in->fs_screenshot_path)) {
        storage_norm_copy(out->folders[FS_FOLDER_SCREENSHOTS], MAX_OSPATH, in->fs_screenshot_path);
    } else if (Q_stricmp(in->fs_screenshot_path, "system") == 0 &&
               out->mode == FS_STORAGE_MODE_NORMAL &&
               in->os_pictures_root[0]) {
        if (in->profile_key[0])
            storage_join(out->folders[FS_FOLDER_SCREENSHOTS], MAX_OSPATH, in->os_pictures_root, in->profile_key);
        else
            storage_norm_copy(out->folders[FS_FOLDER_SCREENSHOTS], MAX_OSPATH, in->os_pictures_root);
    } else {
        storage_join(out->folders[FS_FOLDER_SCREENSHOTS], MAX_OSPATH, gamedir, "screenshots");
    }

    /* Videos path resolution */
    if (in->fs_video_path[0] && Q_stricmp(in->fs_video_path, "homedir") != 0 &&
        Q_stricmp(in->fs_video_path, "system") != 0 &&
        FS_Storage_ValidateCustomPath(in->fs_video_path)) {
        storage_norm_copy(out->folders[FS_FOLDER_VIDEOS], MAX_OSPATH, in->fs_video_path);
    } else if (Q_stricmp(in->fs_video_path, "system") == 0 &&
               out->mode == FS_STORAGE_MODE_NORMAL &&
               in->os_videos_root[0]) {
        if (in->profile_key[0])
            storage_join(out->folders[FS_FOLDER_VIDEOS], MAX_OSPATH, in->os_videos_root, in->profile_key);
        else
            storage_norm_copy(out->folders[FS_FOLDER_VIDEOS], MAX_OSPATH, in->os_videos_root);
    } else {
        storage_join(out->folders[FS_FOLDER_VIDEOS], MAX_OSPATH, gamedir, "videos");
    }
}

bool FS_Storage_IsSafeCacheFile(const char *name)
{
    if (!name || !name[0])
        return false;

    const char *dot = strrchr(name, '.');
    if (!dot || dot == name)
        return false;

    /* Explicit regenerable cache extensions ONLY */
    static const char *const kAllowed[] = {
        ".bin",
        ".fnnav",
        ".cache",
        ".mip",
        ".tmp",
        ".vkcache",
        ".glcache",
    };

    for (size_t i = 0; i < q_countof(kAllowed); ++i) {
        if (!Q_stricmp(dot, kAllowed[i]))
            return true;
    }
    return false;
}

bool FS_Storage_CanCleanCacheRoot(const fs_storage_paths_t *paths, const char *basedir)
{
    if (!paths)
        return false;

    const char *cache = paths->folders[FS_FOLDER_CACHE];
    if (!cache[0] || !FS_Storage_ValidateCustomPath(cache))
        return false;

    /* Cache root must never equal or enclose any user-data or install directory */
    static const fs_managed_folder_t kProtected[] = {
        FS_FOLDER_HOME,
        FS_FOLDER_SAVES,
        FS_FOLDER_CONFIGS,
        FS_FOLDER_SCREENSHOTS,
        FS_FOLDER_VIDEOS,
        FS_FOLDER_DEMOS,
        FS_FOLDER_LOGS,
        FS_FOLDER_CRASHES,
    };
    for (size_t i = 0; i < q_countof(kProtected); ++i) {
        const char *prot = paths->folders[kProtected[i]];
        if (prot[0] && storage_is_same_or_ancestor(cache, prot))
            return false;
    }

    if (basedir && basedir[0] && storage_is_same_or_ancestor(cache, basedir))
        return false;

    /* Also refuse if cache directly equals saves/configs/home even under weird casing */
    if (storage_path_equals(cache, paths->folders[FS_FOLDER_HOME]) ||
        storage_path_equals(cache, paths->folders[FS_FOLDER_CONFIGS]))
        return false;

    return true;
}

static void storage_measure_r(const char *dir_path, fs_dir_usage_t *out, int depth, int max_depth)
{
    if (!dir_path || !dir_path[0] || depth > max_depth)
        return;

#ifdef _WIN32
    char pattern[MAX_OSPATH];
    if (Q_snprintf(pattern, sizeof(pattern), "%s/*", dir_path) >= sizeof(pattern))
        return;
    for (char *p = pattern; *p; ++p) {
        if (*p == '/')
            *p = '\\';
    }
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        char child[MAX_OSPATH];
        if (Q_snprintf(child, sizeof(child), "%s/%s", dir_path, fd.cFileName) >= sizeof(child))
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            storage_measure_r(child, out, depth + 1, max_depth);
        } else {
            uint64_t sz = ((uint64_t)fd.nFileSizeHigh << 32) | (uint64_t)fd.nFileSizeLow;
            out->bytes += sz;
            out->files++;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *dir = opendir(dir_path);
    if (!dir)
        return;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
            continue;
        char child[MAX_OSPATH];
        if (Q_snprintf(child, sizeof(child), "%s/%s", dir_path, de->d_name) >= sizeof(child))
            continue;
        struct stat st;
        if (lstat(child, &st) != 0)
            continue;
        if (S_ISLNK(st.st_mode))
            continue;
        if (S_ISDIR(st.st_mode)) {
            storage_measure_r(child, out, depth + 1, max_depth);
        } else if (S_ISREG(st.st_mode)) {
            out->bytes += (uint64_t)st.st_size;
            out->files++;
        }
    }
    closedir(dir);
#endif
}

bool FS_Storage_MeasureDir(const char *dir_path, fs_dir_usage_t *out, int max_depth)
{
    if (!out)
        return false;
    out->bytes = 0;
    out->files = 0;
    if (!dir_path || !dir_path[0])
        return false;
    if (max_depth < 0)
        max_depth = 0;
    if (max_depth > 8)
        max_depth = 8;
    storage_measure_r(dir_path, out, 0, max_depth);
    return true;
}

static void storage_clean_r(const char *dir_path, int depth, int max_depth,
                            uint32_t *files_removed, uint64_t *bytes_freed)
{
    if (!dir_path || !dir_path[0] || depth > max_depth)
        return;

#ifdef _WIN32
    char pattern[MAX_OSPATH];
    if (Q_snprintf(pattern, sizeof(pattern), "%s/*", dir_path) >= sizeof(pattern))
        return;
    for (char *p = pattern; *p; ++p) {
        if (*p == '/')
            *p = '\\';
    }
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        char child[MAX_OSPATH];
        if (Q_snprintf(child, sizeof(child), "%s/%s", dir_path, fd.cFileName) >= sizeof(child))
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            storage_clean_r(child, depth + 1, max_depth, files_removed, bytes_freed);
            _rmdir(child); /* removes only if now empty */
        } else if (FS_Storage_IsSafeCacheFile(fd.cFileName)) {
            uint64_t sz = ((uint64_t)fd.nFileSizeHigh << 32) | (uint64_t)fd.nFileSizeLow;
            if (remove(child) == 0) {
                if (files_removed) (*files_removed)++;
                if (bytes_freed) (*bytes_freed) += sz;
            }
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *dir = opendir(dir_path);
    if (!dir)
        return;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
            continue;
        char child[MAX_OSPATH];
        if (Q_snprintf(child, sizeof(child), "%s/%s", dir_path, de->d_name) >= sizeof(child))
            continue;
        struct stat st;
        if (lstat(child, &st) != 0 || S_ISLNK(st.st_mode))
            continue;
        if (S_ISDIR(st.st_mode)) {
            storage_clean_r(child, depth + 1, max_depth, files_removed, bytes_freed);
            (void)rmdir(child);
        } else if (S_ISREG(st.st_mode) && FS_Storage_IsSafeCacheFile(de->d_name)) {
            uint64_t sz = (uint64_t)st.st_size;
            if (unlink(child) == 0) {
                if (files_removed) (*files_removed)++;
                if (bytes_freed) (*bytes_freed) += sz;
            }
        }
    }
    closedir(dir);
#endif
}

bool FS_Storage_CleanCacheDir(const fs_storage_paths_t *paths, const char *basedir,
                              uint32_t *files_removed, uint64_t *bytes_freed)
{
    if (files_removed) *files_removed = 0;
    if (bytes_freed) *bytes_freed = 0;

    if (!FS_Storage_CanCleanCacheRoot(paths, basedir))
        return false;

    storage_clean_r(paths->folders[FS_FOLDER_CACHE], 0, 6, files_removed, bytes_freed);
    return true;
}

const char *FS_Storage_FolderName(fs_managed_folder_t folder)
{
    switch (folder) {
    case FS_FOLDER_HOME:        return "Home / User Data";
    case FS_FOLDER_SAVES:       return "Saves";
    case FS_FOLDER_CONFIGS:     return "Configs";
    case FS_FOLDER_SCREENSHOTS: return "Screenshots";
    case FS_FOLDER_VIDEOS:      return "Videos";
    case FS_FOLDER_DEMOS:       return "Demos";
    case FS_FOLDER_LOGS:        return "Logs";
    case FS_FOLDER_CRASHES:     return "Crashes";
    case FS_FOLDER_CACHE:       return "Cache";
    default:                    return "Unknown";
    }
}

const char *FS_Storage_ModeName(fs_storage_mode_t mode)
{
    switch (mode) {
    case FS_STORAGE_MODE_PORTABLE:         return "portable";
    case FS_STORAGE_MODE_ISOLATED_HOMEDIR: return "isolated-homedir";
    case FS_STORAGE_MODE_NORMAL:
    default:                               return "normal";
    }
}

void FS_Storage_FormatBytes(uint64_t bytes, char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return;
    if (bytes < 1024ULL) {
        Q_snprintf(out, out_size, "%u B", (unsigned)bytes);
    } else if (bytes < 1024ULL * 1024ULL) {
        Q_snprintf(out, out_size, "%.1f KiB", (double)bytes / 1024.0);
    } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        Q_snprintf(out, out_size, "%.2f MiB", (double)bytes / (1024.0 * 1024.0));
    } else {
        Q_snprintf(out, out_size, "%.2f GiB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    }
}

static void storage_sanitize_token(const char *src, const char *fallback,
                                   char *dst, size_t dst_size)
{
    if (!dst || dst_size == 0)
        return;

    size_t w = 0;
    if (src && *src) {
        /* Strip leading path prefix and trailing extension (e.g. maps/base1.bsp -> base1) */
        const char *base = src;
        for (const char *p = src; *p; ++p) {
            if (*p == '/' || *p == '\\')
                base = p + 1;
        }
        for (const char *p = base; *p && *p != '.' && w + 1 < dst_size; ++p) {
            unsigned char c = (unsigned char)*p;
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
                dst[w++] = (char)c;
            } else if (c >= 'A' && c <= 'Z') {
                dst[w++] = (char)(c - 'A' + 'a');
            } else if (c == ' ') {
                dst[w++] = '_';
            }
        }
    }
    dst[w] = '\0';
    if (w == 0 && fallback) {
        Q_strlcpy(dst, fallback, dst_size);
    }
}

bool FS_Storage_FormatAutoScreenshotBase(char *out, size_t out_size,
                                         const char *profile, const char *map,
                                         int year, int month, int day,
                                         int hour, int minute, int second)
{
    if (!out || out_size < 32)
        return false;

    char prof_tok[32];
    char map_tok[48];
    storage_sanitize_token(profile, "fntech2", prof_tok, sizeof(prof_tok));
    storage_sanitize_token(map, "menu", map_tok, sizeof(map_tok));

    if (year < 1970 || year > 9999) year = 1970;
    if (month < 1 || month > 12)    month = 1;
    if (day < 1 || day > 31)        day = 1;
    if (hour < 0 || hour > 23)      hour = 0;
    if (minute < 0 || minute > 59)  minute = 0;
    if (second < 0 || second > 59)  second = 0;

    return Q_snprintf(out, out_size, "%s_%s_%04d-%02d-%02d_%02d-%02d-%02d",
                      prof_tok, map_tok, year, month, day, hour, minute, second) < out_size;
}

static char storage_active_mapname[MAX_QPATH];

void FS_Storage_SetActiveMapName(const char *map)
{
    if (!map || !*map) {
        storage_active_mapname[0] = '\0';
        return;
    }
    Q_strlcpy(storage_active_mapname, map, sizeof(storage_active_mapname));
}

const char *FS_Storage_GetActiveMapName(void)
{
    return storage_active_mapname;
}

#ifndef FNTECH2_STORAGE_TEST_ONLY

static cvar_t *fs_cachepath;
static cvar_t *fs_screenshotPath;
static cvar_t *fs_videoPath;
static bool storage_initialized;
static fs_storage_paths_t storage_active;

#if USE_SDL && USE_CLIENT
static SDL_Mutex *picker_mutex;
static bool picker_pending;
static bool picker_has_result;
static char picker_target_cvar[64];
static char picker_result_path[MAX_OSPATH];
#endif

static bool storage_mkdir_p(const char *dir_path)
{
    if (!dir_path || !dir_path[0])
        return false;
    char tmp[MAX_OSPATH];
    if (Q_snprintf(tmp, sizeof(tmp), "%s/.", dir_path) >= sizeof(tmp))
        return false;
    return FS_CreatePath(tmp) == 0;
}

static bool storage_is_portable(void)
{
    cvar_t *p = Cvar_FindVar("fs_portable");
    if (p && p->integer != 0)
        return true;
    FILE *fp = fopen("./portable.txt", "rb");
    if (fp) {
        fclose(fp);
        return true;
    }
    return false;
}

static bool storage_is_explicit_homedir(void)
{
    if (!sys_homedir)
        return false;
    return strcmp(sys_homedir->string, sys_homedir->default_string) != 0;
}

void FS_Storage_Refresh(void)
{
    fs_storage_inputs_t in;
    memset(&in, 0, sizeof(in));

    Sys_GetExecutableDir(in.exe_dir, sizeof(in.exe_dir));
    if (sys_homedir && sys_homedir->string[0])
        Q_strlcpy(in.homedir, sys_homedir->string, sizeof(in.homedir));
    if (fs_gamedir[0])
        Q_strlcpy(in.gamedir, fs_gamedir, sizeof(in.gamedir));
    if (sys_basedir && sys_basedir->string[0])
        Q_strlcpy(in.basedir, sys_basedir->string, sizeof(in.basedir));

    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    if (prof && prof->key)
        Q_strlcpy(in.profile_key, prof->key, sizeof(in.profile_key));
    else
        Q_strlcpy(in.profile_key, "q2", sizeof(in.profile_key));

    Sys_GetCacheDir(in.os_cache_root, sizeof(in.os_cache_root));
    Sys_GetPicturesDir(in.os_pictures_root, sizeof(in.os_pictures_root));
    Sys_GetVideosDir(in.os_videos_root, sizeof(in.os_videos_root));

    if (fs_cachepath && fs_cachepath->string[0])
        Q_strlcpy(in.fs_cachepath, fs_cachepath->string, sizeof(in.fs_cachepath));
    if (fs_screenshotPath && fs_screenshotPath->string[0])
        Q_strlcpy(in.fs_screenshot_path, fs_screenshotPath->string, sizeof(in.fs_screenshot_path));
    if (fs_videoPath && fs_videoPath->string[0])
        Q_strlcpy(in.fs_video_path, fs_videoPath->string, sizeof(in.fs_video_path));

    in.portable = storage_is_portable();
    in.explicit_homedir = storage_is_explicit_homedir();

    FS_Storage_ResolvePaths(&in, &storage_active);
}

static void fs_storage_cvar_changed(cvar_t *self)
{
    (void)self;
    FS_Storage_Refresh();
}

void FS_Storage_GetActivePaths(fs_storage_paths_t *out)
{
    if (!out)
        return;
    FS_Storage_Refresh();
    *out = storage_active;
}

bool FS_Storage_BuildCacheFilePath(const char *subpath, char *out, size_t out_size)
{
    if (!subpath || !subpath[0] || !out || out_size == 0)
        return false;
    if (strstr(subpath, ".."))
        return false;

    FS_Storage_Refresh();
    const char *root = storage_active.folders[FS_FOLDER_CACHE];
    if (!root[0])
        return false;

    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    const char *pkey = (prof && prof->key && prof->key[0]) ? prof->key : "q2";

    char full[MAX_OSPATH];
    if (Q_snprintf(full, sizeof(full), "%s/%s/%s", root, pkey, subpath) >= sizeof(full))
        return false;
    storage_norm_copy(out, out_size, full);
    (void)FS_CreatePath(out);
    return true;
}

bool FS_Storage_GetScreenshotDir(char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return false;
    FS_Storage_Refresh();
    if (!storage_active.folders[FS_FOLDER_SCREENSHOTS][0])
        return false;
    return Q_strlcpy(out, storage_active.folders[FS_FOLDER_SCREENSHOTS], out_size) < out_size;
}

bool FS_Storage_GetVideoDir(char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return false;
    FS_Storage_Refresh();
    if (!storage_active.folders[FS_FOLDER_VIDEOS][0])
        return false;
    return Q_strlcpy(out, storage_active.folders[FS_FOLDER_VIDEOS], out_size) < out_size;
}

bool FS_Storage_OpenFolder(fs_managed_folder_t folder, char *status_out, size_t status_size)
{
    if (status_out && status_size > 0)
        status_out[0] = '\0';
    if (folder < 0 || folder >= FS_FOLDER_COUNT) {
        if (status_out && status_size > 0)
            Q_strlcpy(status_out, "Invalid folder selector.", status_size);
        return false;
    }

    FS_Storage_Refresh();
    const char *target = storage_active.folders[folder];
    if (!target[0]) {
        if (status_out && status_size > 0)
            Q_strlcpy(status_out, "Folder path is not configured.", status_size);
        return false;
    }

    /* Fail-closed guards BEFORE creating any directory on dedicated/Gaming Mode */
    if (COM_DEDICATED) {
        if (status_out && status_size > 0)
            Q_strlcpy(status_out, "File manager commands are disabled on dedicated servers.", status_size);
        return false;
    }
    if (Sys_IsSteamOSGamingMode()) {
        if (status_out && status_size > 0)
            Q_strlcpy(status_out, "File manager commands are disabled in SteamOS Gaming Mode.", status_size);
        return false;
    }
    if (Sys_IsHeadlessSession()) {
        if (status_out && status_size > 0)
            Q_strlcpy(status_out, "File manager commands are disabled in headless mode.", status_size);
        return false;
    }

    (void)storage_mkdir_p(target);

    char err[256];
    if (!Sys_OpenFolderInFileManager(target, err, sizeof(err))) {
        if (status_out && status_size > 0)
            Q_strlcpy(status_out, err[0] ? err : "Could not open folder.", status_size);
        return false;
    }

    if (status_out && status_size > 0)
        Q_snprintf(status_out, status_size, "Opened %s: %s", FS_Storage_FolderName(folder), target);
    return true;
}

bool FS_Storage_CleanCaches(uint32_t *files_removed, uint64_t *bytes_freed,
                            char *status_out, size_t status_size)
{
    uint32_t removed = 0;
    uint64_t freed = 0;
    FS_Storage_Refresh();

    const char *basedir = (sys_basedir && sys_basedir->string[0]) ? sys_basedir->string : "";
    bool ok = FS_Storage_CleanCacheDir(&storage_active, basedir, &removed, &freed);
    if (files_removed) *files_removed = removed;
    if (bytes_freed) *bytes_freed = freed;

    if (status_out && status_size > 0) {
        if (!ok) {
            Q_strlcpy(status_out, "Cache clean refused: cache root is not safely isolated from user data.", status_size);
        } else {
            char sz_buf[32];
            FS_Storage_FormatBytes(freed, sz_buf, sizeof(sz_buf));
            Q_snprintf(status_out, status_size, "Cleared %u cache file(s) (%s freed).", removed, sz_buf);
        }
    }
    return ok;
}

#if USE_SDL && USE_CLIENT
static void SDLCALL storage_folder_dialog_cb(void *userdata, const char *const *filelist, int filter)
{
    (void)userdata;
    (void)filter;
    if (!picker_mutex)
        return;
    SDL_LockMutex(picker_mutex);
    picker_pending = false;
    if (filelist && filelist[0] && filelist[0][0]) {
        storage_norm_copy(picker_result_path, sizeof(picker_result_path), filelist[0]);
        picker_has_result = true;
    }
    SDL_UnlockMutex(picker_mutex);
}
#endif

bool FS_Storage_RequestFolderPicker(const char *cvar_name, char *status_out, size_t status_size)
{
    if (status_out && status_size > 0)
        status_out[0] = '\0';
    if (!cvar_name || !cvar_name[0])
        return false;

    if (COM_DEDICATED) {
        if (status_out && status_size > 0)
            Q_strlcpy(status_out, "Folder picker is unavailable on dedicated servers.", status_size);
        return false;
    }
    if (Sys_IsSteamOSGamingMode()) {
        if (status_out && status_size > 0)
            Q_strlcpy(status_out, "Folder picker is disabled in SteamOS Gaming Mode.", status_size);
        return false;
    }
    if (Sys_IsHeadlessSession()) {
        if (status_out && status_size > 0)
            Q_strlcpy(status_out, "Folder picker is unavailable in headless mode.", status_size);
        return false;
    }

#if USE_SDL && USE_CLIENT
    if (!picker_mutex)
        picker_mutex = SDL_CreateMutex();
    if (!picker_mutex)
        return false;

    SDL_LockMutex(picker_mutex);
    if (picker_pending) {
        SDL_UnlockMutex(picker_mutex);
        if (status_out && status_size > 0)
            Q_strlcpy(status_out, "A folder picker dialog is already open.", status_size);
        return false;
    }
    picker_pending = true;
    picker_has_result = false;
    picker_result_path[0] = '\0';
    Q_strlcpy(picker_target_cvar, cvar_name, sizeof(picker_target_cvar));
    SDL_UnlockMutex(picker_mutex);

    FS_Storage_Refresh();
    const char *default_loc = storage_active.folders[FS_FOLDER_HOME];
    if (!Q_stricmp(cvar_name, "fs_screenshotPath"))
        default_loc = storage_active.folders[FS_FOLDER_SCREENSHOTS];
    else if (!Q_stricmp(cvar_name, "fs_videoPath"))
        default_loc = storage_active.folders[FS_FOLDER_VIDEOS];
    else if (!Q_stricmp(cvar_name, "fs_cachepath"))
        default_loc = storage_active.folders[FS_FOLDER_CACHE];

    SDL_ShowOpenFolderDialog(storage_folder_dialog_cb, NULL, NULL, default_loc, false);
    if (status_out && status_size > 0)
        Q_snprintf(status_out, status_size, "Choose folder for %s...", cvar_name);
    return true;
#else
    if (status_out && status_size > 0)
        Q_strlcpy(status_out, "Native folder picker requires SDL3 client support.", status_size);
    return false;
#endif
}

void FS_Storage_PollFolderDialog(void)
{
#if USE_SDL && USE_CLIENT
    if (!picker_mutex)
        return;

    char target_cvar[64] = { 0 };
    char chosen[MAX_OSPATH] = { 0 };
    bool got = false;

    SDL_LockMutex(picker_mutex);
    if (picker_has_result) {
        Q_strlcpy(target_cvar, picker_target_cvar, sizeof(target_cvar));
        Q_strlcpy(chosen, picker_result_path, sizeof(chosen));
        picker_has_result = false;
        got = true;
    }
    SDL_UnlockMutex(picker_mutex);

    if (got && target_cvar[0] && chosen[0]) {
        if (!FS_Storage_ValidateCustomPath(chosen)) {
            Com_WPrintf("Ignored invalid folder path '%s' for %s.\n", chosen, target_cvar);
            return;
        }
        Cvar_Set(target_cvar, chosen);
        FS_Storage_Refresh();
        Com_Printf("Updated %s -> %s\n", target_cvar, chosen);
    }
#endif
}

static void FS_Paths_f(void)
{
    FS_Storage_Refresh();
    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    Com_Printf("fnTech2 Storage Paths (profile=%s, mode=%s):\n",
               (prof && prof->key) ? prof->key : "unknown",
               FS_Storage_ModeName(storage_active.mode));
    Com_Printf("  %-18s : %s\n", "Base Install",
               (sys_basedir && sys_basedir->string[0]) ? sys_basedir->string : "(unset)");
    for (int i = 0; i < FS_FOLDER_COUNT; ++i) {
        fs_dir_usage_t usage;
        FS_Storage_MeasureDir(storage_active.folders[i], &usage, 4);
        char sz[32];
        FS_Storage_FormatBytes(usage.bytes, sz, sizeof(sz));
        Com_Printf("  %-18s : %s (%u files, %s)\n",
                   FS_Storage_FolderName((fs_managed_folder_t)i),
                   storage_active.folders[i],
                   usage.files,
                   sz);
    }
}

static void fs_open_folder_cmd(fs_managed_folder_t folder)
{
    char msg[320];
    if (FS_Storage_OpenFolder(folder, msg, sizeof(msg)))
        Com_Printf("%s\n", msg);
    else
        Com_WPrintf("%s\n", msg);
}

static void FS_OpenSaveFolder_f(void)        { fs_open_folder_cmd(FS_FOLDER_SAVES); }
static void FS_OpenConfigFolder_f(void)      { fs_open_folder_cmd(FS_FOLDER_CONFIGS); }
static void FS_OpenScreenshotsFolder_f(void) { fs_open_folder_cmd(FS_FOLDER_SCREENSHOTS); }
static void FS_OpenVideosFolder_f(void)      { fs_open_folder_cmd(FS_FOLDER_VIDEOS); }
static void FS_OpenDemosFolder_f(void)       { fs_open_folder_cmd(FS_FOLDER_DEMOS); }
static void FS_OpenLogsFolder_f(void)        { fs_open_folder_cmd(FS_FOLDER_LOGS); }
static void FS_OpenCrashesFolder_f(void)     { fs_open_folder_cmd(FS_FOLDER_CRASHES); }
static void FS_OpenCacheFolder_f(void)       { fs_open_folder_cmd(FS_FOLDER_CACHE); }

static void FS_CacheClear_f(void)
{
    char msg[256];
    if (FS_Storage_CleanCaches(NULL, NULL, msg, sizeof(msg)))
        Com_Printf("%s\n", msg);
    else
        Com_WPrintf("%s\n", msg);
}

static void fs_pick_folder_cmd(const char *cvar_name)
{
    char msg[256];
    if (FS_Storage_RequestFolderPicker(cvar_name, msg, sizeof(msg)))
        Com_Printf("%s\n", msg);
    else
        Com_WPrintf("%s\n", msg);
}

static void FS_PickScreenshotsFolder_f(void) { fs_pick_folder_cmd("fs_screenshotPath"); }
static void FS_PickVideosFolder_f(void)      { fs_pick_folder_cmd("fs_videoPath"); }
static void FS_PickCacheFolder_f(void)       { fs_pick_folder_cmd("fs_cachepath"); }

static const cmdreg_t c_storage[] = {
    { "paths",                 FS_Paths_f },
    { "openSaveFolder",        FS_OpenSaveFolder_f },
    { "openConfigFolder",      FS_OpenConfigFolder_f },
    { "openScreenshotsFolder", FS_OpenScreenshotsFolder_f },
    { "openVideosFolder",      FS_OpenVideosFolder_f },
    { "openDemosFolder",       FS_OpenDemosFolder_f },
    { "openLogsFolder",        FS_OpenLogsFolder_f },
    { "openCrashesFolder",     FS_OpenCrashesFolder_f },
    { "openCacheFolder",       FS_OpenCacheFolder_f },
    { "cache_clear",           FS_CacheClear_f },
    { "pickScreenshotsFolder", FS_PickScreenshotsFolder_f },
    { "pickVideosFolder",      FS_PickVideosFolder_f },
    { "pickCacheFolder",       FS_PickCacheFolder_f },
    { NULL }
};

void FS_Storage_Init(void)
{
    if (!storage_initialized) {
        fs_cachepath = Cvar_Get("fs_cachepath", "", CVAR_ARCHIVE);
        fs_screenshotPath = Cvar_Get("fs_screenshotPath", "system", CVAR_ARCHIVE);
        fs_videoPath = Cvar_Get("fs_videoPath", "system", CVAR_ARCHIVE);
        fs_cachepath->changed = fs_storage_cvar_changed;
        fs_screenshotPath->changed = fs_storage_cvar_changed;
        fs_videoPath->changed = fs_storage_cvar_changed;
        Cmd_Register(c_storage);
        storage_initialized = true;
    }
    FS_Storage_Refresh();
}

void FS_Storage_Shutdown(void)
{
    if (storage_initialized) {
        Cmd_Deregister(c_storage);
        storage_initialized = false;
    }
#if USE_SDL && USE_CLIENT
    if (picker_mutex) {
        SDL_DestroyMutex(picker_mutex);
        picker_mutex = NULL;
    }
    picker_pending = false;
    picker_has_result = false;
#endif
}

#endif /* !FNTECH2_STORAGE_TEST_ONLY */
