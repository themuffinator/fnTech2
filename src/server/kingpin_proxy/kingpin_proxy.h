/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

Isolated Kingpin: Life of Crime (1999) server game ABI proxy (GetGameAPI v3)
and server-side Protocol 31/32 snapshot/messaging bridge.

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "shared/kingpin_game.h"
#include "shared/game.h"
#include "common/kingpin_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

struct client_s;
struct client_frame_s;
struct q2proto_svc_message_s;

/* Clean-room Kingpin player movement (shared by server proxy & client prediction) */
void Kingpin_Pmove(kp_pmove_t *pmove, float airaccelerate);

/* Kingpin native game module ABI proxy entry point */
game_export_t *GetKingpinProxy(game_import_t *import, void *kp_entry, int *out_apiversion);

/* Server-side Kingpin Protocol 31/32 helpers (called only when Com_GameIsKingpin()) */
void KP_SV_ClearLevelState(void);
void KP_SV_CreateBaselines(struct client_s *client);
void KP_SV_WriteGamestate(struct client_s *client);
void KP_SV_BuildClientFrame(struct client_s *client, const struct client_frame_s *frame);
bool KP_SV_WriteFrameToClient(struct client_s *client, unsigned maxsize);
void KP_SV_WriteServerData(struct client_s *client);
void KP_SV_WriteSvcMessage(struct client_s *client, const struct q2proto_svc_message_s *msg);
void KP_SV_StartSound(const vec3_t origin, edict_t *edict, int channel,
                      int soundindex, float volume, float attenuation, float timeofs);

/* Direct ABI helper for Kingpin voice_pitch lookup on a server edict index */
float KP_SV_GetEdictVoicePitch(int entnum);

#ifdef __cplusplus
}
#endif
