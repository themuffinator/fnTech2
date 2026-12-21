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

#include "shared/shared.h"

#ifdef __cplusplus
extern "C" {
#endif

void HUD_TouchSoFPics(void);
void HUD_DrawSoF(vrect_t hud_vrect, const player_state_t *ps);
void HUD_DrawSoFOverlaysOnly(vrect_t hud_vrect, const player_state_t *ps);

#ifdef __cplusplus
}
#endif
