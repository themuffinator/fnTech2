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

#include "shared/sin_game.h"
#include "shared/game.h"
#include "common/pmove.h"

#ifdef __cplusplus
extern "C" {
#endif

void Sin_Pmove(sin_pmove_t *pmove);
int Sin_RemapConfigstring(int sin_index, const cs_remap_t *csr);
uint16_t Sin_CalcCRC(const unsigned char *start, int count);

game_export_t *GetSinProxy(game_import_t *import, void *sin_entry, int *out_apiversion);

#ifdef __cplusplus
}
#endif
