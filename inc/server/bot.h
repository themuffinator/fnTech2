/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

/*
 * bot.h -- Server-side C11 entry points for fnTech2's bot & runtime navigation
 * subsystem. Included by src/server/ sources; bridges into src/bot/ via bot_api.h.
 */

#pragma once

#include "shared/shared.h"
#include "shared/game.h"
#include "server/bot_api.h"

void SV_Bot_Init(void);
void SV_Bot_Shutdown(void);
void SV_Bot_LoadMap(const char *map_name);
void SV_Bot_UnloadMap(void);

void SV_Bot_PreFrame(void);
void SV_Bot_PostFrame(void);
void SV_Bot_OnSound(const vec3_t origin, const edict_t *ent,
                    soundchan_t channel, int soundindex,
                    float volume, float attenuation);
void SV_Bot_OnChat(int sender_client, bool team_only, const char *text);
void SV_Bot_OnClientDisconnect(int client_num);
void SV_Bot_OnMapChanged(void);

void SV_Bot_RegisterEdict(const edict_t *edict);
void SV_Bot_UnRegisterEdict(const edict_t *edict);
GoalReturnCode SV_Bot_MoveToPoint(const edict_t *bot, const vec3_t point, float move_tolerance);
GoalReturnCode SV_Bot_FollowActor(const edict_t *bot, const edict_t *actor);
bool SV_Bot_GetPathToGoal(const PathRequest *request, PathInfo *info);

bool SV_Bot_UseLegacyNav(void);
int SV_Bot_CountHumanClients(void);
