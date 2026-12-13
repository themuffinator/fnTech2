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
 * Clean-room Win32 x86 quake2.dll import-bridge shim for retail Heretic II
 * native DLLs (base/gamex86.dll). Built strictly as a tiny companion DLL next
 * to fntech2.exe / fntech2.ded.exe on Windows x86 and preloaded ONLY when the
 * immutable heretic2 game profile is active.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define H2_QUAKE2_SHIM_STANDALONE 1
#include "common/h2_quake2_shim.h"

static h2_shim_callbacks_t g_cb;
static h2_cvar_t g_fallback_cvars[64];
static int g_fallback_count;

static h2_cvar_t *fallback_cvar(const char *name, const char *val, int flags)
{
    if (!name)
        name = "";
    if (!val)
        val = "";
    for (int i = 0; i < g_fallback_count; i++) {
        if (_stricmp(g_fallback_cvars[i].name, name) == 0)
            return &g_fallback_cvars[i];
    }
    if (g_fallback_count >= 64)
        return &g_fallback_cvars[0];
    h2_cvar_t *c = &g_fallback_cvars[g_fallback_count++];
    memset(c, 0, sizeof(*c));
    c->name = _strdup(name);
    c->string = _strdup(val);
    c->flags = flags;
    c->value = (float)atof(val);
    return c;
}

__declspec(dllexport) void __cdecl FNTech2_BindH2Shim(const h2_shim_callbacks_t *callbacks)
{
    if (callbacks)
        g_cb = *callbacks;
    else
        memset(&g_cb, 0, sizeof(g_cb));
}

__declspec(dllexport) void __cdecl Com_Printf(const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 1, fmt ? fmt : "", ap);
    buf[sizeof(buf) - 1] = '\0';
    va_end(ap);
    if (g_cb.com_printf)
        g_cb.com_printf(buf);
}

__declspec(dllexport) void __cdecl Com_DPrintf(const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 1, fmt ? fmt : "", ap);
    buf[sizeof(buf) - 1] = '\0';
    va_end(ap);
    if (g_cb.com_dprintf)
        g_cb.com_dprintf(buf);
}

__declspec(dllexport) void __cdecl Com_Error(int code, const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 1, fmt ? fmt : "", ap);
    buf[sizeof(buf) - 1] = '\0';
    va_end(ap);
    if (g_cb.com_error)
        g_cb.com_error(code, buf);
}

__declspec(dllexport) void __cdecl Sys_Error(const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 1, fmt ? fmt : "", ap);
    buf[sizeof(buf) - 1] = '\0';
    va_end(ap);
    if (g_cb.sys_error)
        g_cb.sys_error(buf);
}

__declspec(dllexport) h2_cvar_t * __cdecl Cvar_Get(const char *name, const char *val, int flags)
{
    if (g_cb.cvar_get)
        return g_cb.cvar_get(name, val, flags);
    return fallback_cvar(name, val, flags);
}

__declspec(dllexport) h2_cvar_t * __cdecl Cvar_Set(const char *name, const char *val)
{
    if (g_cb.cvar_set)
        return g_cb.cvar_set(name, val);
    h2_cvar_t *c = fallback_cvar(name, val, 0);
    if (val) {
        free(c->string);
        c->string = _strdup(val);
        c->value = (float)atof(val);
    }
    return c;
}

__declspec(dllexport) void __cdecl Cvar_SetValue(const char *name, float val)
{
    if (g_cb.cvar_set_value) {
        g_cb.cvar_set_value(name, val);
        return;
    }
    char buf[64];
    _snprintf(buf, sizeof(buf) - 1, "%g", (double)val);
    buf[sizeof(buf) - 1] = '\0';
    Cvar_Set(name, buf);
}

__declspec(dllexport) int __cdecl FS_FOpenFile(const char *filename, FILE **out_file)
{
    if (out_file)
        *out_file = NULL;
    if (g_cb.fs_fopen_file)
        return g_cb.fs_fopen_file(filename, out_file);
    return -1;
}

__declspec(dllexport) void __cdecl FS_FCloseFile(FILE *file)
{
    if (!file)
        return;
    if (g_cb.fs_fclose_file) {
        g_cb.fs_fclose_file(file);
        return;
    }
    fclose(file);
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved)
{
    (void)hinst;
    (void)reason;
    (void)reserved;
    return TRUE;
}
