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

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

static int test_catalog_entries(void)
{
    CHECK(Com_GameProfileCount() == 4);
    CHECK(Com_GameProfileByIndex(4) == NULL);
    CHECK(Com_GameProfileById(FNTECH2_PROFILE_INVALID) == NULL);

    const fntech2_game_profile_t *q2 = Com_FindGameProfile("q2");
    CHECK(q2 != NULL);
    CHECK(q2->id == FNTECH2_PROFILE_Q2);
    CHECK(strcmp(q2->base_game, "baseq2") == 0);
    CHECK(q2->discovery_mode == FNTECH2_DISCOVERY_CLASSIC);
    CHECK(Com_FindGameProfile("Quake2") == q2);
    CHECK(Com_FindGameProfile("Q2-RETAIL") == q2);

    const fntech2_game_profile_t *q2_demo = Com_FindGameProfile("q2-demo");
    CHECK(q2_demo != NULL);
    CHECK(q2_demo->id == FNTECH2_PROFILE_Q2_DEMO);
    CHECK(q2_demo->discovery_mode == FNTECH2_DISCOVERY_EXPLICIT);
    CHECK(Com_FindGameProfile("q2demo") == q2_demo);
    CHECK(Com_FindGameProfile("QUAKE2-DEMO") == q2_demo);

    const fntech2_game_profile_t *q2_test = Com_FindGameProfile("q2-test");
    CHECK(q2_test != NULL);
    CHECK(q2_test->id == FNTECH2_PROFILE_Q2_TEST);
    CHECK(q2_test->discovery_mode == FNTECH2_DISCOVERY_EXPLICIT);
    CHECK(q2_test->module_abi == FNTECH2_MODULE_ABI_Q2TEST);
    CHECK(Com_FindGameProfile("Q2Test") == q2_test);

    const fntech2_game_profile_t *q2re = Com_FindGameProfile("q2re");
    CHECK(q2re != NULL);
    CHECK(q2re->id == FNTECH2_PROFILE_Q2RE);
    CHECK(q2re->discovery_mode == FNTECH2_DISCOVERY_RERELEASE);
    CHECK(q2re->module_abi == FNTECH2_MODULE_ABI_RERELEASE);
    CHECK(strcmp(q2re->retail_win_module, "game_x64.dll") == 0);
    CHECK(Com_FindGameProfile("quake2re") == q2re);
    CHECK(Com_FindGameProfile("RERELEASE") == q2re);

    CHECK(Com_FindGameProfile(NULL) == NULL);
    CHECK(Com_FindGameProfile("") == NULL);
    CHECK(Com_FindGameProfile("q3") == NULL);
    return 0;
}

static int test_resolution_and_legacy_bridge(void)
{
    const fntech2_game_profile_t *resolved = NULL;
    char err[256] = { 0 };

    CHECK(Com_ResolveGameProfileRequest("auto", 1, false, &resolved, err, sizeof(err)));
    CHECK(resolved != NULL && resolved->id == FNTECH2_PROFILE_Q2RE);

    CHECK(Com_ResolveGameProfileRequest("auto", 0, true, &resolved, err, sizeof(err)));
    CHECK(resolved != NULL && resolved->id == FNTECH2_PROFILE_Q2);

    CHECK(Com_ResolveGameProfileRequest("auto", -1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != NULL && resolved->id == FNTECH2_PROFILE_Q2RE);

    CHECK(Com_ResolveGameProfileRequest("q2-test", 1, true, &resolved, err, sizeof(err)));
    CHECK(resolved != NULL && resolved->id == FNTECH2_PROFILE_Q2_TEST);

    CHECK(!Com_ResolveGameProfileRequest("invalid-game", 1, false, &resolved, err, sizeof(err)));
    CHECK(resolved == NULL);
    CHECK(strstr(err, "Unknown com_gameProfile") != NULL);
    CHECK(strstr(err, "q2-test") != NULL);
    return 0;
}

static int test_immutability(void)
{
    char err[256] = { 0 };

    Com_ResetGameProfileForTests();
    CHECK(!Com_GameProfileIsActivated());
    CHECK(Com_ActiveGameProfile() == NULL);
    CHECK(Com_ActiveGameProfileId() == FNTECH2_PROFILE_INVALID);

    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_INVALID, err, sizeof(err)));
    CHECK(!Com_GameProfileIsActivated());

    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_Q2_DEMO, err, sizeof(err)));
    CHECK(Com_GameProfileIsActivated());
    CHECK(Com_ActiveGameProfileId() == FNTECH2_PROFILE_Q2_DEMO);

    /* Activating the same profile again is idempotent. */
    CHECK(Com_ActivateGameProfileId(FNTECH2_PROFILE_Q2_DEMO, err, sizeof(err)));

    /* Switching to another profile must fail. */
    CHECK(!Com_ActivateGameProfileId(FNTECH2_PROFILE_Q2RE, err, sizeof(err)));
    CHECK(strstr(err, "immutable") != NULL);
    CHECK(Com_ActiveGameProfileId() == FNTECH2_PROFILE_Q2_DEMO);

    Com_ResetGameProfileForTests();
    return 0;
}

int main(void)
{
    if (test_catalog_entries() != 0)
        return 1;
    if (test_resolution_and_legacy_bridge() != 0)
        return 1;
    if (test_immutability() != 0)
        return 1;

    printf("game_profile_tests: PASS (4 profiles verified)\n");
    return 0;
}
