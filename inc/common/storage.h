/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "shared/shared.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FS_STORAGE_MODE_NORMAL = 0,
    FS_STORAGE_MODE_PORTABLE = 1,
    FS_STORAGE_MODE_ISOLATED_HOMEDIR = 2
} fs_storage_mode_t;

typedef enum {
    FS_FOLDER_HOME = 0,
    FS_FOLDER_SAVES,
    FS_FOLDER_CONFIGS,
    FS_FOLDER_SCREENSHOTS,
    FS_FOLDER_VIDEOS,
    FS_FOLDER_DEMOS,
    FS_FOLDER_LOGS,
    FS_FOLDER_CRASHES,
    FS_FOLDER_CACHE,
    FS_FOLDER_COUNT
} fs_managed_folder_t;

typedef struct {
    char exe_dir[MAX_OSPATH];
    char homedir[MAX_OSPATH];
    char gamedir[MAX_OSPATH];
    char basedir[MAX_OSPATH];
    char profile_key[64];
    char os_cache_root[MAX_OSPATH];
    char os_pictures_root[MAX_OSPATH];
    char os_videos_root[MAX_OSPATH];
    char fs_cachepath[MAX_OSPATH];
    char fs_screenshot_path[MAX_OSPATH];
    char fs_video_path[MAX_OSPATH];
    bool portable;
    bool explicit_homedir;
} fs_storage_inputs_t;

typedef struct {
    fs_storage_mode_t mode;
    char folders[FS_FOLDER_COUNT][MAX_OSPATH];
} fs_storage_paths_t;

typedef struct {
    uint64_t bytes;
    uint32_t files;
} fs_dir_usage_t;

/* Pure, unit-testable policy & safety helpers */
bool FS_Storage_ValidateCustomPath(const char *path);
void FS_Storage_ResolvePaths(const fs_storage_inputs_t *in, fs_storage_paths_t *out);
bool FS_Storage_IsSafeCacheFile(const char *name);
bool FS_Storage_CanCleanCacheRoot(const fs_storage_paths_t *paths, const char *basedir);
bool FS_Storage_MeasureDir(const char *dir_path, fs_dir_usage_t *out, int max_depth);
bool FS_Storage_CleanCacheDir(const fs_storage_paths_t *paths, const char *basedir,
                              uint32_t *files_removed, uint64_t *bytes_freed);
const char *FS_Storage_FolderName(fs_managed_folder_t folder);
const char *FS_Storage_ModeName(fs_storage_mode_t mode);
void FS_Storage_FormatBytes(uint64_t bytes, char *out, size_t out_size);
bool FS_Storage_FormatAutoScreenshotBase(char *out, size_t out_size,
                                         const char *profile, const char *map,
                                         int year, int month, int day,
                                         int hour, int minute, int second);
void FS_Storage_SetActiveMapName(const char *map);
const char *FS_Storage_GetActiveMapName(void);

/* Engine runtime API */
void FS_Storage_Init(void);
void FS_Storage_Refresh(void);
void FS_Storage_Shutdown(void);
void FS_Storage_GetActivePaths(fs_storage_paths_t *out);
bool FS_Storage_BuildCacheFilePath(const char *subpath, char *out, size_t out_size);
bool FS_Storage_GetScreenshotDir(char *out, size_t out_size);
bool FS_Storage_GetVideoDir(char *out, size_t out_size);
bool FS_Storage_OpenFolder(fs_managed_folder_t folder, char *status_out, size_t status_size);
bool FS_Storage_CleanCaches(uint32_t *files_removed, uint64_t *bytes_freed,
                            char *status_out, size_t status_size);
bool FS_Storage_RequestFolderPicker(const char *cvar_name, char *status_out, size_t status_size);
void FS_Storage_PollFolderDialog(void);

#ifdef __cplusplus
}
#endif
