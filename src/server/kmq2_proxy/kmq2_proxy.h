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

#include "shared/kmq2_game.h"
#include "shared/game.h"
#include "common/pmove.h"

typedef struct {
    float   maxspeed;
    float   duckspeed;
    float   waterspeed;
    float   accelerate;
    float   stopspeed;
    float   fly_speed_mult;
    float   airaccelerate;
} kmq2_pmove_params_t;

void Kmq2_Pmove(kmq2_pmove_t *pmove, const kmq2_pmove_params_t *params);
int Kmq2_RemapConfigstring(int kmq2_index, const cs_remap_t *csr);

game_export_t *GetKmq2Proxy(game_import_t *import, void *kmq2_entry, kmq2_abi_mode_t abi_mode, int *out_apiversion);
