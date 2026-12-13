/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char *name;
    char *value;
} mod_cfg_cvar_entry_t;

typedef struct {
    char                 *key_bindings[512];
    mod_cfg_cvar_entry_t *cvars;
    size_t                cvar_count;
    size_t                cvar_capacity;
    bool                  valid;
} mod_cfg_snapshot_t;

void ModCfg_InitSnapshot(mod_cfg_snapshot_t *snap);
void ModCfg_FreeSnapshot(mod_cfg_snapshot_t *snap);

// Capture current archived cvars & keybinds as the authoritative base-game snapshot.
void ModCfg_CaptureBaseSnapshot(void);
bool ModCfg_HasBaseSnapshot(void);

// Restore clean base-game snapshot into memory before entering/switching a mod
// so prior mod keybinds/HUD cvars never leak into another mod or clobber base config.
void ModCfg_RestoreBaseSnapshot(void);

// Atomically write either the full base config (when in base game) or a clean
// mod-scoped delta overlay (when inside a mod with fs_mod_config_isolation 1).
bool ModCfg_WriteConfigAtomic(const char *cfg_name);

// Pure diff helper for deterministic unit tests: writes only keybinds/cvars
// differing from `base` into `out_buf`.
size_t ModCfg_FormatDeltaBuffer(const mod_cfg_snapshot_t *base,
                                const mod_cfg_snapshot_t *current,
                                char *out_buf,
                                size_t out_size);

void ModCfg_Shutdown(void);

#ifdef __cplusplus
}
#endif
