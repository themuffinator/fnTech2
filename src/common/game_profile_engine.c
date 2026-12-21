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

#include "shared/shared.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/game_manager.h"
#include "common/steam.h"
#include "system/system.h"

#include <stdlib.h>
#include <string.h>

static void Com_GameList_f(void)
{
    const fntech2_game_profile_t *active = Com_ActiveGameProfile();
    const size_t count = Com_GameProfileCount();
    Com_Printf("Registered fnTech2 game profiles (%zu):\n", count);
    for (size_t i = 0; i < count; i++) {
        const fntech2_game_profile_t *p = Com_GameProfileByIndex(i);
        const char *marker = (active && active->id == p->id) ? "*" : " ";
        Com_Printf(" %s %-12s %-25s base=%-6s retail=%s (%s)\n",
                   marker, p->key, p->title, p->base_game,
                   p->retail_win_module, p->retail_win_arch);
        Com_Printf("               protocols: %s\n", p->protocols_summary);
        Com_Printf("               status:    %s\n", p->status_summary);
    }
}

void Com_InitGameProfile(void)
{
    char err_buf[512] = { 0 };
    const fntech2_game_profile_t *profile = NULL;

    bool legacy_explicit = false;
    int legacy_mode = RERELEASE_MODE_YES;
    if (com_rerelease && com_rerelease->string[0] && Q_stricmp(com_rerelease->string, "auto")) {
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
    const bool is_auto = !requested || !requested[0] || !Q_stricmp(requested, "auto");

    if (!is_auto) {
        if (!Com_ResolveGameProfileRequest(requested, legacy_mode, legacy_explicit,
                                           &profile, err_buf, sizeof(err_buf))) {
            Com_Error(ERR_FATAL, "%s", err_buf);
        }
    } else if (legacy_explicit && legacy_mode != RERELEASE_MODE_NEVER) {
        if (!Com_ResolveGameProfileRequest("auto", legacy_mode, true,
                                           &profile, err_buf, sizeof(err_buf))) {
            Com_Error(ERR_FATAL, "%s", err_buf);
        }
    } else {
        /* Probe explicit basedir, then local executable directory, then store discovery. */
        fntech2_detection_inputs_t inputs;
        memset(&inputs, 0, sizeof(inputs));
        inputs.requested_profile = "auto";

        const bool explicit_basedir = sys_basedir &&
            strcmp(sys_basedir->string, sys_basedir->default_string) != 0;
        if (explicit_basedir) {
            inputs.base_path = sys_basedir->string;
        } else if (sys_basedir && sys_basedir->string[0]) {
            inputs.app_path = sys_basedir->string;
        }

        char store_bufs[FNTECH2_PROFILE_COUNT][MAX_OSPATH];
        memset(store_bufs, 0, sizeof(store_bufs));
        /* Local app_path markers take strict precedence over store discovery in
         * Com_DetectGameProfile(); avoid querying Steam/VDF if local data exists. */
        const bool local_app_has_markers = !explicit_basedir && inputs.app_path &&
            inputs.app_path[0] &&
            (Com_ProbeGameProfileMarkers(inputs.app_path) != FNTECH2_MARKER_NONE);
        if (!explicit_basedir && !local_app_has_markers &&
            (!legacy_explicit || legacy_mode != RERELEASE_MODE_NEVER)) {
            for (size_t i = 0; i < Com_GameProfileCount(); i++) {
                const fntech2_game_profile_t *cand = Com_GameProfileByIndex(i);
                if (!cand || !cand->steam_app_id)
                    continue;
                if (Steam_FindProfilePath(cand, store_bufs[cand->id], sizeof(store_bufs[cand->id]))) {
                    inputs.store_paths[cand->id] = store_bufs[cand->id];
                }
            }
        }

        fntech2_detection_result_t det = Com_DetectGameProfile(&inputs);
        if (det.status == FNTECH2_DETECTION_OK && det.profile) {
            profile = det.profile;
        } else if (det.status == FNTECH2_DETECTION_AMBIGUOUS) {
            char matched[256] = { 0 };
            Com_GameManagerFormatMarkerProfiles(det.matched_markers, matched, sizeof(matched));
            Com_Error(ERR_FATAL,
                      "Ambiguous game data detected (%s) via %s. "
                      "Launch via fntech2-launcher or pass +set com_gameProfile <q1|q1re|qw|hexen2|hw|q2|q2-demo|q2-test|q2re|kmq2|gravitybone|tfol|aqtion|dday|paintball2|kingpin|sin|heretic2|daikatana|anachronox|ufoai|sof>.",
                      matched, Com_GameDetectionEvidenceName(det.evidence));
        } else if (det.status == FNTECH2_DETECTION_UNRECOGNIZED_PAK) {
            Com_Error(ERR_FATAL,
                      "Unrecognized archive data found in '%s'. "
                      "Pass an explicit +set com_gameProfile <q1|q1re|qw|hexen2|hw|q2|q2-demo|q2-test|q2re|kmq2|gravitybone|tfol|aqtion|dday|paintball2|kingpin|sin|heretic2|daikatana|anachronox|ufoai|sof> if using custom archives.",
                      explicit_basedir ? sys_basedir->string : (sys_basedir ? sys_basedir->string : "."));
        } else {
            /* Nothing found by archive markers yet (e.g. headless tool/help or GOG/Xbox-only install);
             * fall back cleanly to q2re on x64 or q2 on x86, preserving existing startup ergonomics. */
#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__)
            profile = Com_GameProfileById(FNTECH2_PROFILE_Q2RE);
#else
            profile = Com_GameProfileById(FNTECH2_PROFILE_Q2);
#endif
        }
    }

    if (!Com_ActivateGameProfileId(profile->id, err_buf, sizeof(err_buf))) {
        Com_Error(ERR_FATAL, "%s", err_buf);
    }

    /* Re-base any engine cvars created before profile activation (e.g., Con_Init
     * fonts/backgrounds and allow_download) against the active profile policy. */
    Cvar_ApplyProfilePolicy();

    if (com_gameProfile) {
        Cvar_SetByVar(com_gameProfile, profile->key, FROM_CODE);
    }

    int effective_rerelease = RERELEASE_MODE_NO;
    if (profile->discovery_mode == FNTECH2_DISCOVERY_RERELEASE) {
        effective_rerelease = RERELEASE_MODE_YES;
    } else if (profile->discovery_mode == FNTECH2_DISCOVERY_EXPLICIT) {
        effective_rerelease = RERELEASE_MODE_NEVER;
    }
    if (legacy_explicit && legacy_mode == RERELEASE_MODE_NEVER) {
        effective_rerelease = RERELEASE_MODE_NEVER;
    }

    if (com_rerelease) {
        Cvar_SetByVar(com_rerelease, va("%d", effective_rerelease), FROM_CODE);
    }

    Cmd_AddCommand("gameList", Com_GameList_f);

    Com_Printf("Game profile: %s (%s) [base=%s, config=%s, retail=%s/%s]\n",
               profile->key, profile->title, profile->base_game,
               Com_GameManagerConfigFile(profile, COM_DEDICATED),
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
