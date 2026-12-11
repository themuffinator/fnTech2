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

#include "common/game_profile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FNTECH2_GAME_PROFILE_TEST_ONLY
#include "shared/shared.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "system/system.h"
#endif

static const fntech2_game_profile_t g_profiles[] = {
    {
        .id                 = FNTECH2_PROFILE_Q2,
        .key                = "q2",
        .aliases            = { "quake2", "q2-retail", NULL, NULL },
        .title              = "Quake II",
        .base_game          = "baseq2",
        .config_file        = "fntech2config.cfg",
        .steam_app_id       = "2320",
        .discovery_mode     = FNTECH2_DISCOVERY_CLASSIC,
        .module_abi         = FNTECH2_MODULE_ABI_CLASSIC_V3,
        .retail_win_module  = "gamex86.dll",
        .retail_win_arch    = "x86",
        .protocols_summary  = "34 (vanilla), 35 (R1Q2), 36 (Q2PRO), 26 (legacy demos)",
        .status_summary     = "Experimental; classic retail & mission pack compatibility gates open",
    },
    {
        .id                 = FNTECH2_PROFILE_Q2_DEMO,
        .key                = "q2-demo",
        .aliases            = { "q2demo", "quake2-demo", NULL, NULL },
        .title              = "Quake II Demo",
        .base_game          = "baseq2",
        .config_file        = "fntech2config.cfg",
        .steam_app_id       = NULL,
        .discovery_mode     = FNTECH2_DISCOVERY_EXPLICIT,
        .module_abi         = FNTECH2_MODULE_ABI_CLASSIC_V3,
        .retail_win_module  = "gamex86.dll",
        .retail_win_arch    = "x86",
        .protocols_summary  = "26-34 (official demo/shareware releases)",
        .status_summary     = "Experimental; official demo/shareware protocol & module gates open",
    },
    {
        .id                 = FNTECH2_PROFILE_Q2_TEST,
        .key                = "q2-test",
        .aliases            = { "q2test", "quake2-test", NULL, NULL },
        .title              = "Quake II Test",
        .base_game          = "baseq2",
        .config_file        = "fntech2config.cfg",
        .steam_app_id       = NULL,
        .discovery_mode     = FNTECH2_DISCOVERY_EXPLICIT,
        .module_abi         = FNTECH2_MODULE_ABI_Q2TEST,
        .retail_win_module  = "gamex86.dll",
        .retail_win_arch    = "x86",
        .protocols_summary  = "pre-release q2test (offline SP test; contract audit open)",
        .status_summary     = "Experimental; 1997 pre-release q2test contract audit & gates open",
    },
    {
        .id                 = FNTECH2_PROFILE_Q2RE,
        .key                = "q2re",
        .aliases            = { "quake2re", "q2-rerelease", "rerelease", NULL },
        .title              = "Quake II Rerelease",
        .base_game          = "baseq2",
        .config_file        = "fntech2config.cfg",
        .steam_app_id       = "2320",
        .discovery_mode     = FNTECH2_DISCOVERY_RERELEASE,
        .module_abi         = FNTECH2_MODULE_ABI_RERELEASE,
        .retail_win_module  = "game_x64.dll",
        .retail_win_arch    = "x64",
        .protocols_summary  = "1038 (Q2REPRO), 2023 (KEX), 2022 (KEX demos)",
        .status_summary     = "Experimental; inherited q2repro baseline; compatibility gates open",
    },
};

static const size_t g_profile_count = sizeof(g_profiles) / sizeof(g_profiles[0]);
static const fntech2_game_profile_t *g_active_profile = NULL;

static int ascii_tolower(int c)
{
    if (c >= 'A' && c <= 'Z') {
        return c + ('a' - 'A');
    }
    return c;
}

static bool ascii_streq_ci(const char *a, const char *b)
{
    if (!a || !b) {
        return false;
    }
    while (*a && *b) {
        if (ascii_tolower((unsigned char)*a) != ascii_tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void write_error(char *err_buf, size_t err_size, const char *msg)
{
    if (!err_buf || err_size == 0) {
        return;
    }
    snprintf(err_buf, err_size, "%s", msg ? msg : "");
}

size_t Com_GameProfileCount(void)
{
    return g_profile_count;
}

const fntech2_game_profile_t *Com_GameProfileByIndex(size_t index)
{
    if (index >= g_profile_count) {
        return NULL;
    }
    return &g_profiles[index];
}

const fntech2_game_profile_t *Com_GameProfileById(fntech2_profile_id_t id)
{
    for (size_t i = 0; i < g_profile_count; i++) {
        if (g_profiles[i].id == id) {
            return &g_profiles[i];
        }
    }
    return NULL;
}

const fntech2_game_profile_t *Com_FindGameProfile(const char *name)
{
    if (!name || !name[0]) {
        return NULL;
    }
    for (size_t i = 0; i < g_profile_count; i++) {
        const fntech2_game_profile_t *p = &g_profiles[i];
        if (ascii_streq_ci(name, p->key)) {
            return p;
        }
        for (size_t a = 0; a < FNTECH2_MAX_PROFILE_ALIASES && p->aliases[a]; a++) {
            if (ascii_streq_ci(name, p->aliases[a])) {
                return p;
            }
        }
    }
    return NULL;
}

bool Com_ResolveGameProfileRequest(const char *requested,
                                   int legacy_rerelease_mode,
                                   bool legacy_rerelease_explicit,
                                   const fntech2_game_profile_t **out_profile,
                                   char *err_buf,
                                   size_t err_size)
{
    if (!out_profile) {
        write_error(err_buf, err_size, "Internal error: out_profile is NULL");
        return false;
    }

    *out_profile = NULL;

    if (!requested || !requested[0] || ascii_streq_ci(requested, "auto")) {
        if (legacy_rerelease_explicit && legacy_rerelease_mode == FNTECH2_DISCOVERY_CLASSIC) {
            *out_profile = Com_GameProfileById(FNTECH2_PROFILE_Q2);
        } else {
            *out_profile = Com_GameProfileById(FNTECH2_PROFILE_Q2RE);
        }
        return *out_profile != NULL;
    }

    const fntech2_game_profile_t *found = Com_FindGameProfile(requested);
    if (!found) {
        if (err_buf && err_size > 0) {
            snprintf(err_buf, err_size,
                     "Unknown com_gameProfile '%s'. Valid profiles: q2, q2-demo, q2-test, q2re (or auto).",
                     requested);
        }
        return false;
    }

    *out_profile = found;
    return true;
}

bool Com_ActivateGameProfileId(fntech2_profile_id_t id,
                               char *err_buf,
                               size_t err_size)
{
    const fntech2_game_profile_t *profile = Com_GameProfileById(id);
    if (!profile) {
        write_error(err_buf, err_size, "Cannot activate unknown game profile id.");
        return false;
    }

    if (g_active_profile) {
        if (g_active_profile->id == id) {
            return true;
        }
        if (err_buf && err_size > 0) {
            snprintf(err_buf, err_size,
                     "Cannot switch active game profile from '%s' to '%s': profile selection is immutable for the process lifetime.",
                     g_active_profile->key, profile->key);
        }
        return false;
    }

    g_active_profile = profile;
    return true;
}

bool Com_GameProfileIsActivated(void)
{
    return g_active_profile != NULL;
}

const fntech2_game_profile_t *Com_ActiveGameProfile(void)
{
    return g_active_profile;
}

fntech2_profile_id_t Com_ActiveGameProfileId(void)
{
    return g_active_profile ? g_active_profile->id : FNTECH2_PROFILE_INVALID;
}

#ifdef FNTECH2_GAME_PROFILE_TEST_ONLY

void Com_ResetGameProfileForTests(void)
{
    g_active_profile = NULL;
}

#else

static void Com_GameList_f(void)
{
    const fntech2_game_profile_t *active = Com_ActiveGameProfile();
    Com_Printf("Registered fnTech2 game profiles (%zu):\n", g_profile_count);
    for (size_t i = 0; i < g_profile_count; i++) {
        const fntech2_game_profile_t *p = &g_profiles[i];
        const char *marker = (active && active->id == p->id) ? "*" : " ";
        Com_Printf(" %s %-8s  %-20s  base=%-6s  retail=%s (%s)\n",
                   marker, p->key, p->title, p->base_game,
                   p->retail_win_module, p->retail_win_arch);
        Com_Printf("             protocols: %s\n", p->protocols_summary);
        Com_Printf("             status:    %s\n", p->status_summary);
    }
}

void Com_InitGameProfile(void)
{
    char err_buf[256] = { 0 };
    const fntech2_game_profile_t *profile = NULL;

    bool legacy_explicit = false;
    int legacy_mode = RERELEASE_MODE_YES;
    if (com_rerelease && com_rerelease->string[0] && !ascii_streq_ci(com_rerelease->string, "auto")) {
        char *endptr = NULL;
        long parsed = strtol(com_rerelease->string, &endptr, 10);
        if (endptr && endptr != com_rerelease->string && *endptr == '\0' &&
            (parsed == RERELEASE_MODE_NEVER || parsed == RERELEASE_MODE_NO || parsed == RERELEASE_MODE_YES)) {
            legacy_explicit = true;
            legacy_mode = (int)parsed;
        } else {
            Com_Error(ERR_FATAL,
                      "Invalid com_rerelease value '%s'. Expected -1, 0, 1, or auto (prefer +set com_gameProfile).",
                      com_rerelease->string);
        }
    }

    const char *requested = com_gameProfile ? com_gameProfile->string : "auto";
    if (!Com_ResolveGameProfileRequest(requested, legacy_mode, legacy_explicit,
                                       &profile, err_buf, sizeof(err_buf))) {
        Com_Error(ERR_FATAL, "%s", err_buf);
    }

    if (!Com_ActivateGameProfileId(profile->id, err_buf, sizeof(err_buf))) {
        Com_Error(ERR_FATAL, "%s", err_buf);
    }

    if (com_gameProfile) {
        Cvar_SetByVar(com_gameProfile, profile->key, FROM_CODE);
    }

    int effective_rerelease = (int)profile->discovery_mode;
    if (legacy_explicit && legacy_mode == RERELEASE_MODE_NEVER) {
        effective_rerelease = RERELEASE_MODE_NEVER;
    }

    if (com_rerelease) {
        Cvar_SetByVar(com_rerelease, va("%d", effective_rerelease), FROM_CODE);
    }

    Cmd_AddCommand("gameList", Com_GameList_f);

    Com_Printf("Game profile: %s (%s) [base=%s, retail=%s/%s]\n",
               profile->key, profile->title, profile->base_game,
               profile->retail_win_module, profile->retail_win_arch);
}

void Com_LockGameProfileCvars(void)
{
    if (com_gameProfile) {
        com_gameProfile->flags |= CVAR_ROM;
    }
    if (com_rerelease) {
        com_rerelease->flags |= CVAR_ROM;
    }
}

#endif
