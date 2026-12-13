/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

Clean-room Kingpin: Life of Crime (1999) client subsystem:
Protocol 31/32 parser, .dm2 demo record/playback, multi-part MDX entities
and viewmodels, actor skin resolution, world fog/flares/juniors, temp
entities, muzzle flashes, entity events, prediction, and HUD rendering.

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "shared/shared.h"
#include "shared/game.h"
#include "shared/kingpin_game.h"
#include "common/kingpin_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

void CL_KP_ClearState(void);
bool CL_KP_ParseServerMessage(bool seeking);
void CL_KP_EmitDemoHeader(void);
void CL_KP_EmitDemoFrame(void);
void CL_KP_PrepRefresh(void);
void CL_KP_RegisterTEntSounds(void);
void CL_KP_UpdateConfigstring(int index);
void CL_KP_LoadClientinfo(int player, const char *s);
void CL_KP_EntityEvent(int entnum);
void CL_KP_AddPacketEntities(void);
void CL_KP_AddViewWeapon(void);
void CL_KP_PredictMovement(void);
void CL_KP_TouchPics(void);
void CL_KP_DrawHUD(vrect_t hud_vrect, int32_t playernum, const player_state_t *ps);
void CL_KP_DrawLayout(vrect_t hud_vrect, const cg_server_data_t *data, int32_t playernum, const player_state_t *ps);

#ifdef __cplusplus
}
#endif
