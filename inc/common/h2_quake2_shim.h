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
 * Clean-room Win32 x86 quake2.dll bridge shim contract for retail Heretic II
 * native modules (base/gamex86.dll), which import 7 symbols directly from
 * quake2.dll in addition to H2Common.dll.
 */

#pragma once

#if defined(H2_QUAKE2_SHIM_STANDALONE)
#include <stdbool.h>
#include <stdint.h>
typedef struct h2_cvar_s {
    char                *name;
    char                *string;
    char                *latched_string;
    int                 flags;
    int                 modified;
    float               value;
    struct h2_cvar_s    *next;
} h2_cvar_t;
#else
#include "shared/heretic2_game.h"
#endif
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct h2_shim_callbacks_s {
    void        (*com_printf)(const char *msg);
    void        (*com_dprintf)(const char *msg);
    void        (*com_error)(int code, const char *msg);
    void        (*sys_error)(const char *msg);
    h2_cvar_t   *(*cvar_get)(const char *name, const char *val, int flags);
    h2_cvar_t   *(*cvar_set)(const char *name, const char *val);
    void        (*cvar_set_value)(const char *name, float val);
    int         (*fs_fopen_file)(const char *filename, FILE **out_file);
    void        (*fs_fclose_file)(FILE *file);
} h2_shim_callbacks_t;

typedef void (*h2_shim_bind_fn_t)(const h2_shim_callbacks_t *callbacks);

/*
 * Prepare the native module host environment when loading a Heretic II game
 * library on Windows x86: preloads sibling quake2.dll (clean-room fnTech2 shim)
 * and <basedir>/H2Common.dll so Windows resolves gamex86.dll imports cleanly.
 */
void H2_ReserveNativeModuleBase(const char *basedir);
void H2_PrepareNativeModuleHost(const char *basedir);

/* Bind the quake2.dll shim's shadow cvar/FS/log callbacks (called by proxy). */
void H2_BindQuake2Shim(const h2_shim_callbacks_t *callbacks);

/* Shared shadow h2_cvar_t helper accessible to both gamedll shim and proxy. */
h2_cvar_t *H2_ShadowCvar_Get(const char *name, const char *val, int flags);
h2_cvar_t *H2_ShadowCvar_Set(const char *name, const char *val, bool force);
float H2_ShadowCvar_VariableValue(const char *name);
void H2_ShadowCvar_SyncAll(void);
void H2_ShadowCvar_Shutdown(void);

#ifdef __cplusplus
}
#endif
