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

#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    FNTECH2_PROFILE_INVALID = 0,
    FNTECH2_PROFILE_Q2,
    FNTECH2_PROFILE_Q2_DEMO,
    FNTECH2_PROFILE_Q2_TEST,
    FNTECH2_PROFILE_Q2RE,
    FNTECH2_PROFILE_COUNT
} fntech2_profile_id_t;

typedef enum {
    FNTECH2_MODULE_ABI_CLASSIC_V3 = 0,
    FNTECH2_MODULE_ABI_Q2TEST,
    FNTECH2_MODULE_ABI_RERELEASE
} fntech2_module_abi_t;

typedef enum {
    FNTECH2_DISCOVERY_EXPLICIT = -1,
    FNTECH2_DISCOVERY_CLASSIC = 0,
    FNTECH2_DISCOVERY_RERELEASE = 1
} fntech2_discovery_mode_t;

#define FNTECH2_MAX_PROFILE_ALIASES 4

typedef struct {
    fntech2_profile_id_t        id;
    const char                  *key;
    const char                  *aliases[FNTECH2_MAX_PROFILE_ALIASES];
    const char                  *title;
    const char                  *base_game;
    const char                  *config_file;
    const char                  *steam_app_id;
    fntech2_discovery_mode_t    discovery_mode;
    fntech2_module_abi_t        module_abi;
    const char                  *retail_win_module;
    const char                  *retail_win_arch;
    const char                  *protocols_summary;
    const char                  *status_summary;
} fntech2_game_profile_t;

size_t Com_GameProfileCount(void);
const fntech2_game_profile_t *Com_GameProfileByIndex(size_t index);
const fntech2_game_profile_t *Com_GameProfileById(fntech2_profile_id_t id);
const fntech2_game_profile_t *Com_FindGameProfile(const char *name);

bool Com_ResolveGameProfileRequest(const char *requested,
                                   int legacy_rerelease_mode,
                                   bool legacy_rerelease_explicit,
                                   const fntech2_game_profile_t **out_profile,
                                   char *err_buf,
                                   size_t err_size);

bool Com_ActivateGameProfileId(fntech2_profile_id_t id,
                               char *err_buf,
                               size_t err_size);

bool Com_GameProfileIsActivated(void);
const fntech2_game_profile_t *Com_ActiveGameProfile(void);
fntech2_profile_id_t Com_ActiveGameProfileId(void);

#ifdef FNTECH2_GAME_PROFILE_TEST_ONLY
void Com_ResetGameProfileForTests(void);
#else
void Com_InitGameProfile(void);
void Com_LockGameProfileCvars(void);
#endif
