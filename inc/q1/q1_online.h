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

#ifndef FNTECH2_Q1_ONLINE_H
#define FNTECH2_Q1_ONLINE_H

#include "common/online_provider_api.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void Q1_Online_Init(void);
void Q1_Online_Frame(void);
void Q1_Online_Shutdown(void);

fntech2_online_result_t Q1_Online_NotifyAchievement(const char *achievement_id);
fntech2_online_result_t Q1_Online_UpdatePresence(
    const char *map_name, const char *gametype,
    int current_players, int max_players, const char *connect_addr);

#ifdef __cplusplus
}
#endif

#endif /* FNTECH2_Q1_ONLINE_H */
