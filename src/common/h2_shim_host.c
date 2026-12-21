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

/*
 * Engine-side host bridge for Heretic II native modules:
 *   - Maintains the shadow h2_cvar_t table synchronized with fnTech2's cvar
 *     system (shared by both the Win32 quake2.dll shim and heretic2_proxy).
 *   - On Win32 x86, preloads the companion clean-room quake2.dll shim and
 *     <basedir>/H2Common.dll before base/gamex86.dll is loaded.
 */

#include "shared/shared.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/h2_quake2_shim.h"
#include "common/zone.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#endif

#define H2_MAX_SHADOW_CVARS 512

typedef struct {
    h2_cvar_t   h2;
    cvar_t      *engine_var;
    char        *name_buf;
    char        *string_buf;
    char        *latched_buf;
    int         last_modified_count;
} h2_shadow_cvar_entry_t;

static h2_shadow_cvar_entry_t   h2_shadow_cvars[H2_MAX_SHADOW_CVARS];
static int                      h2_num_shadow_cvars;
static h2_shadow_cvar_entry_t   h2_overflow_shadow_cvar;

#if defined(_WIN32) && (defined(_M_IX86) || defined(__i386__))
static HMODULE                  h2_shim_module;
static HMODULE                  h2_common_module;
static void                    *h2_reserved_dll_range;
#endif

static char *h2_dup_str(const char *s)
{
    if (!s)
        s = "";
    size_t len = strlen(s) + 1;
    char *copy = Z_TagMalloc(len, TAG_GENERAL);
    memcpy(copy, s, len);
    return copy;
}

static void h2_sync_shadow_entry(h2_shadow_cvar_entry_t *e)
{
    if (!e || !e->engine_var)
        return;

    const char *src = e->engine_var->string ? e->engine_var->string : "";
    if (!e->string_buf || strcmp(e->string_buf, src) != 0) {
        if (e->string_buf)
            Z_Free(e->string_buf);
        e->string_buf = h2_dup_str(src);
        e->h2.string = e->string_buf;
    }

    const char *latched = e->engine_var->latched_string;
    if (latched) {
        if (!e->latched_buf || strcmp(e->latched_buf, latched) != 0) {
            if (e->latched_buf)
                Z_Free(e->latched_buf);
            e->latched_buf = h2_dup_str(latched);
            e->h2.latched_string = e->latched_buf;
        }
    } else if (e->latched_buf) {
        Z_Free(e->latched_buf);
        e->latched_buf = NULL;
        e->h2.latched_string = NULL;
    }

    e->h2.flags = e->engine_var->flags;
    if (e->engine_var->modified_count != e->last_modified_count) {
        e->h2.modified = 1;
        e->last_modified_count = e->engine_var->modified_count;
    }
    e->h2.value = e->engine_var->value;
}

static h2_shadow_cvar_entry_t *h2_find_or_alloc_shadow(const char *name, cvar_t *engine_var)
{
    if (!name)
        name = "";

    for (int i = 0; i < h2_num_shadow_cvars; i++) {
        if (!Q_stricmp(h2_shadow_cvars[i].name_buf, name)) {
            if (engine_var)
                h2_shadow_cvars[i].engine_var = engine_var;
            h2_sync_shadow_entry(&h2_shadow_cvars[i]);
            return &h2_shadow_cvars[i];
        }
    }

    if (h2_num_shadow_cvars >= H2_MAX_SHADOW_CVARS) {
        Com_WPrintf("Heretic II shadow cvar table full (%d); returning fallback for '%s'\n",
                    H2_MAX_SHADOW_CVARS, name);
        h2_overflow_shadow_cvar.engine_var = engine_var;
        h2_overflow_shadow_cvar.h2.name = (char *)"";
        h2_sync_shadow_entry(&h2_overflow_shadow_cvar);
        return &h2_overflow_shadow_cvar;
    }

    h2_shadow_cvar_entry_t *e = &h2_shadow_cvars[h2_num_shadow_cvars++];
    memset(e, 0, sizeof(*e));
    e->name_buf = h2_dup_str(name);
    e->h2.name = e->name_buf;
    e->engine_var = engine_var;
    if (engine_var)
        e->last_modified_count = engine_var->modified_count;
    if (h2_num_shadow_cvars > 1)
        h2_shadow_cvars[h2_num_shadow_cvars - 2].h2.next = &e->h2;
    h2_sync_shadow_entry(e);
    return e;
}

h2_cvar_t *H2_ShadowCvar_Get(const char *name, const char *val, int flags)
{
    if (!name || !name[0])
        name = "unnamed";

    /*
     * Retail Heretic II gamex86.dll passes password default "" or checks
     * password->string[0] != 0 during ClientConnect; preserve exact default
     * strings (never coerce "" to "0").
     */
    int engine_flags = flags & (CVAR_ARCHIVE | CVAR_USERINFO | CVAR_SERVERINFO |
                                CVAR_NOSET | CVAR_LATCH);
    cvar_t *var = Cvar_Get(name, val ? val : "", engine_flags);
    h2_shadow_cvar_entry_t *e = h2_find_or_alloc_shadow(name, var);
    return &e->h2;
}

h2_cvar_t *H2_ShadowCvar_Set(const char *name, const char *val, bool force)
{
    if (!name || !name[0])
        return NULL;
    cvar_t *var = force ? Cvar_Set(name, val ? val : "")
                        : Cvar_UserSet(name, val ? val : "");
    h2_shadow_cvar_entry_t *e = h2_find_or_alloc_shadow(name, var);
    return &e->h2;
}

float H2_ShadowCvar_VariableValue(const char *name)
{
    if (!name || !name[0])
        return 0.0f;
    cvar_t *var = Cvar_FindVar(name);
    return var ? var->value : 0.0f;
}

void H2_ShadowCvar_SyncAll(void)
{
    for (int i = 0; i < h2_num_shadow_cvars; i++)
        h2_sync_shadow_entry(&h2_shadow_cvars[i]);
}

#if defined(_WIN32) && (defined(_M_IX86) || defined(__i386__))
static void h2_cleanup_temp_files(bool force_close);
#endif

void H2_ShadowCvar_Shutdown(void)
{
#if defined(_WIN32) && (defined(_M_IX86) || defined(__i386__))
    h2_cleanup_temp_files(true);
#endif
    for (int i = 0; i < h2_num_shadow_cvars; i++) {
        Z_Free(h2_shadow_cvars[i].name_buf);
        Z_Free(h2_shadow_cvars[i].string_buf);
        Z_Free(h2_shadow_cvars[i].latched_buf);
    }
    Z_Free(h2_overflow_shadow_cvar.name_buf);
    Z_Free(h2_overflow_shadow_cvar.string_buf);
    Z_Free(h2_overflow_shadow_cvar.latched_buf);
    memset(&h2_overflow_shadow_cvar, 0, sizeof(h2_overflow_shadow_cvar));
    memset(h2_shadow_cvars, 0, sizeof(h2_shadow_cvars));
    h2_num_shadow_cvars = 0;
}

#if defined(_WIN32) && (defined(_M_IX86) || defined(__i386__))

static void h2_shim_com_printf(const char *msg)
{
    if (msg)
        Com_Printf("%s", msg);
}

static void h2_shim_com_dprintf(const char *msg)
{
    if (msg)
        Com_DPrintf("%s", msg);
}

static void h2_shim_com_error(int code, const char *msg)
{
    Com_Error(code == ERR_FATAL ? ERR_FATAL : ERR_DROP, "%s", msg ? msg : "Heretic II error");
}

static void h2_shim_sys_error(const char *msg)
{
    Com_Error(ERR_FATAL, "%s", msg ? msg : "Heretic II system error");
}

static h2_cvar_t *h2_shim_cvar_get(const char *name, const char *val, int flags)
{
    return H2_ShadowCvar_Get(name, val, flags);
}

static h2_cvar_t *h2_shim_cvar_set(const char *name, const char *val)
{
    return H2_ShadowCvar_Set(name, val, true);
}

static void h2_shim_cvar_set_value(const char *name, float val)
{
    char buf[64];
    Q_snprintf(buf, sizeof(buf), "%g", (double)val);
    H2_ShadowCvar_Set(name, buf, true);
}

typedef FILE *(__cdecl *msvcrt_fopen_t)(const char *, const char *);
typedef int   (__cdecl *msvcrt_fclose_t)(FILE *);

static msvcrt_fopen_t  h2_msvcrt_fopen;
static msvcrt_fclose_t h2_msvcrt_fclose;

typedef struct {
    FILE *fp;
    char  path[MAX_PATH];
} h2_temp_file_t;

static h2_temp_file_t h2_temp_files[128];

static void h2_cleanup_temp_files(bool force_close)
{
    for (int i = 0; i < (int)q_countof(h2_temp_files); i++) {
        if (!h2_temp_files[i].fp && !h2_temp_files[i].path[0])
            continue;
        /* If gamex86.dll already closed the FILE* via CRT fclose(), DeleteFileA
         * succeeds without sharing violation (or reports FILE_NOT_FOUND) and we
         * must not double-close fp. Only force-close when the file is still held
         * open (ERROR_SHARING_VIOLATION). */
        DWORD del_err = ERROR_SUCCESS;
        if (h2_temp_files[i].path[0]) {
            if (DeleteFileA(h2_temp_files[i].path)) {
                h2_temp_files[i].fp = NULL;
                h2_temp_files[i].path[0] = '\0';
                continue;
            }
            del_err = GetLastError();
            if (del_err == ERROR_FILE_NOT_FOUND || del_err == ERROR_PATH_NOT_FOUND) {
                h2_temp_files[i].fp = NULL;
                h2_temp_files[i].path[0] = '\0';
                continue;
            }
        }
        if (force_close) {
            if (h2_temp_files[i].fp && (!h2_temp_files[i].path[0] || del_err == ERROR_SHARING_VIOLATION)) {
                if (h2_msvcrt_fclose)
                    h2_msvcrt_fclose(h2_temp_files[i].fp);
                else
                    fclose(h2_temp_files[i].fp);
            }
            if (h2_temp_files[i].path[0])
                DeleteFileA(h2_temp_files[i].path);
            h2_temp_files[i].fp = NULL;
            h2_temp_files[i].path[0] = '\0';
        }
    }
}

static void h2_ensure_msvcrt_io(void)
{
    if (h2_msvcrt_fopen && h2_msvcrt_fclose)
        return;
    HMODULE msvcrt = GetModuleHandleA("msvcrt.dll");
    if (!msvcrt)
        msvcrt = LoadLibraryA("msvcrt.dll");
    if (msvcrt) {
        h2_msvcrt_fopen = (msvcrt_fopen_t)GetProcAddress(msvcrt, "fopen");
        h2_msvcrt_fclose = (msvcrt_fclose_t)GetProcAddress(msvcrt, "fclose");
    }
}

static int h2_shim_fs_fopen_file(const char *filename, FILE **out_file)
{
    if (out_file)
        *out_file = NULL;
    if (!filename || !filename[0])
        return -1;

    void *data = NULL;
    int len = FS_LoadFile(filename, &data);
    if (len < 0 || !data) {
        if (data)
            FS_FreeFile(data);
        return -1;
    }

    if (!out_file) {
        FS_FreeFile(data);
        return len;
    }

    h2_ensure_msvcrt_io();

    char tmp_dir[MAX_PATH];
    char tmp_path[MAX_PATH];
    if (GetTempPathA((DWORD)sizeof(tmp_dir), tmp_dir) == 0 ||
        GetTempFileNameA(tmp_dir, "h2v", 0, tmp_path) == 0) {
        FS_FreeFile(data);
        return -1;
    }

    HANDLE h = CreateFileA(tmp_path,
                           GENERIC_WRITE,
                           0,
                           NULL,
                           CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY,
                           NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DeleteFileA(tmp_path);
        FS_FreeFile(data);
        return -1;
    }

    DWORD written = 0;
    bool ok = (len == 0) || (WriteFile(h, data, (DWORD)len, &written, NULL) && (int)written == len);
    CloseHandle(h);
    FS_FreeFile(data);
    if (!ok) {
        DeleteFileA(tmp_path);
        return -1;
    }

    /* Open via msvcrt.dll!fopen so VC6-built retail gamex86.dll receives a
     * compatible MSVCRT FILE* for its own fread/fseek/fgets/fclose calls. */
    FILE *fp = h2_msvcrt_fopen ? h2_msvcrt_fopen(tmp_path, "rb") : fopen(tmp_path, "rb");
    if (!fp) {
        DeleteFileA(tmp_path);
        return -1;
    }

    /* MSVCRT reuses FILE* slots from its static _iob/pool after gamex86.dll
     * closes an earlier temp handle directly via CRT fclose(). Sweep any stale
     * entry carrying the same FILE* so a later shutdown or fclose won't touch
     * the wrong temp file or double-close the reused handle. */
    for (int i = 0; i < (int)q_countof(h2_temp_files); i++) {
        if (h2_temp_files[i].fp == fp) {
            if (h2_temp_files[i].path[0])
                DeleteFileA(h2_temp_files[i].path);
            h2_temp_files[i].fp = NULL;
            h2_temp_files[i].path[0] = '\0';
        }
    }

    bool tracked = false;
    for (int pass = 0; pass < 2 && !tracked; pass++) {
        if (pass == 1)
            h2_cleanup_temp_files(false);
        for (int i = 0; i < (int)q_countof(h2_temp_files); i++) {
            if (!h2_temp_files[i].fp) {
                h2_temp_files[i].fp = fp;
                Q_strlcpy(h2_temp_files[i].path, tmp_path, sizeof(h2_temp_files[i].path));
                tracked = true;
                break;
            }
        }
    }
    if (!tracked) {
        if (h2_msvcrt_fclose)
            h2_msvcrt_fclose(fp);
        else
            fclose(fp);
        DeleteFileA(tmp_path);
        return -1;
    }

    *out_file = fp;
    return len;
}

static void h2_shim_fs_fclose_file(FILE *file)
{
    if (!file)
        return;
    char path_to_del[MAX_PATH] = { 0 };
    for (int i = 0; i < (int)q_countof(h2_temp_files); i++) {
        if (h2_temp_files[i].fp == file) {
            Q_strlcpy(path_to_del, h2_temp_files[i].path, sizeof(path_to_del));
            h2_temp_files[i].fp = NULL;
            h2_temp_files[i].path[0] = '\0';
            break;
        }
    }
    if (h2_msvcrt_fclose)
        h2_msvcrt_fclose(file);
    else
        fclose(file);
    if (path_to_del[0])
        DeleteFileA(path_to_del);
}

static const h2_shim_callbacks_t h2_default_shim_callbacks = {
    .com_printf     = h2_shim_com_printf,
    .com_dprintf    = h2_shim_com_dprintf,
    .com_error      = h2_shim_com_error,
    .sys_error      = h2_shim_sys_error,
    .cvar_get       = h2_shim_cvar_get,
    .cvar_set       = h2_shim_cvar_set,
    .cvar_set_value = h2_shim_cvar_set_value,
    .fs_fopen_file  = h2_shim_fs_fopen_file,
    .fs_fclose_file = h2_shim_fs_fclose_file,
};

void H2_BindQuake2Shim(const h2_shim_callbacks_t *callbacks)
{
    if (!h2_shim_module)
        return;
    h2_shim_bind_fn_t bind_fn =
        (h2_shim_bind_fn_t)GetProcAddress(h2_shim_module, "FNTech2_BindH2Shim");
    if (bind_fn)
        bind_fn(callbacks);
}

void H2_ReserveNativeModuleBase(const char *basedir)
{
    if (!Com_GameIsHeretic2())
        return;

    /* Preload quake2.dll + H2Common.dll and reserve retail gamex86.dll / Player.dll
     * preferred ImageBase range (0x10F50000..0x11110000, non-ASLR) before GPU/audio
     * drivers fragment that region so cross-process retail savegames keep stable bases. */
    H2_PrepareNativeModuleHost(basedir);
    if (!h2_reserved_dll_range) {
        h2_reserved_dll_range = VirtualAlloc((LPVOID)(uintptr_t)0x10F50000u,
                                             0x1C0000u,
                                             MEM_RESERVE,
                                             PAGE_NOACCESS);
        if (h2_reserved_dll_range) {
            Com_DPrintf("Reserved Heretic II preferred DLL range at %p\n", h2_reserved_dll_range);
        }
    }
}

void H2_PrepareNativeModuleHost(const char *basedir)
{
    if (!Com_GameIsHeretic2())
        return;

    if (h2_reserved_dll_range) {
        VirtualFree(h2_reserved_dll_range, 0, MEM_RELEASE);
        h2_reserved_dll_range = NULL;
    }

    /* 1. Preload fnTech2's companion clean-room quake2.dll shim from the exe directory. */
    if (!h2_shim_module) {
        char exe_path[MAX_PATH];
        DWORD n = GetModuleFileNameA(NULL, exe_path, (DWORD)sizeof(exe_path));
        if (n > 0 && n < sizeof(exe_path)) {
            char *slash = strrchr(exe_path, '\\');
            if (!slash)
                slash = strrchr(exe_path, '/');
            if (slash) {
                slash[1] = '\0';
                char shim_path[MAX_OSPATH];
                if (Q_concat(shim_path, sizeof(shim_path), exe_path, "quake2.dll") < sizeof(shim_path)) {
                    h2_shim_module = LoadLibraryA(shim_path);
                    if (h2_shim_module)
                        Com_DPrintf("Preloaded Heretic II bridge shim from %s\n", shim_path);
                }
            }
        }
    }

    if (h2_shim_module)
        H2_BindQuake2Shim(&h2_default_shim_callbacks);

    /* 2. Preload retail <basedir>/H2Common.dll so gamex86.dll and Player.dll resolve it cleanly. */
    if (!h2_common_module && basedir && basedir[0]) {
        char common_path[MAX_OSPATH];
        if (Q_concat(common_path, sizeof(common_path), basedir, "\\H2Common.dll") < sizeof(common_path)) {
            h2_common_module = LoadLibraryA(common_path);
            if (h2_common_module)
                Com_DPrintf("Preloaded Heretic II runtime %s\n", common_path);
        }
    }
}

#else

void H2_BindQuake2Shim(const h2_shim_callbacks_t *callbacks)
{
    (void)callbacks;
}

void H2_ReserveNativeModuleBase(const char *basedir)
{
    (void)basedir;
}

void H2_PrepareNativeModuleHost(const char *basedir)
{
    (void)basedir;
}

#endif
