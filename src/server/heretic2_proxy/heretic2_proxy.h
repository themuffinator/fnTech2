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

#include "shared/game.h"
#include "shared/heretic2_game.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Initialize the isolated Heretic II server game ABI boundary proxy.
 * Invokes entry(&h2_import) and returns a standard fnTech2 game_export_t *
 * (or NULL if the loaded module's API version != H2_GAME_API_VERSION).
 */
const game_export_t *GetHeretic2Proxy(const game_import_t *import,
                                      void *entry,
                                      int *out_apiversion);

/*
 * Heretic II player movement implementation invoked from gi.Pmove (slot 34).
 */
void Heretic2_Pmove(void *pmove_raw, int server);

/*
 * Remap a Heretic II configstring index (0..1859) into fnTech2's active
 * cs_remap_t index space, or -1 if unmapped.
 */
int Heretic2_RemapConfigstringToEngine(int h2_index, const cs_remap_t *csr);

/*
 * Access the raw 1860-slot Heretic II configstring table for retail .sv2
 * savegame serialization and Protocol 51 network snapshots.
 */
const char *Heretic2_GetRawConfigstring(int h2_index);
void Heretic2_SetRawConfigstring(int h2_index, const char *val);
void Heretic2_ClearRawConfigstrings(void);

/*
 * Replay all currently active persistent effects to a newly spawned client
 * (called when a client enters a level or loads a save).
 */
void Heretic2_SendPersistantEffectsToClient(edict_t *ent);

#ifdef __cplusplus
}
#endif
