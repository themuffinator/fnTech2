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
#include "shared/q2test_game.h"

/*
 * Build an isolated server game_export_t proxy around an October 1997
 * Quake II Test (q2-test) native game library entry point (GetGameAPI).
 */
game_export_t *GetQ2TestProxy(game_import_t *import, void *q2test_entry, int *out_apiversion);
