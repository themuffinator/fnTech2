/*
Copyright (C) 2026 fnTech2 Contributors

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

#pragma once

#include "shared/shared.h"

#define Q2EXP_MAX_ENTSTRING_OVERRIDE_LEN    (4u * 1024u * 1024u)

bool        Q2Exp_IsZaeroMod(const char *mod);
bool        Q2Exp_IsClassicZaeroMod(const char *mod);
bool        Q2Exp_IsJuggernautMod(const char *mod);

const char *Q2Exp_ModFriendlyTitle(const char *mod, bool is_q1);
bool        Q2Exp_IsCoopEndScreenPic(const char *name);
const char *Q2Exp_CoopVictoryNextMap(const char *mod, bool has_jug1_bsp);

bool        Q2Exp_ShouldAllowIndexOverflow(int cvar_val, int g_features_val,
                                           bool is_sound_table, bool is_q2,
                                           const char *mod);

bool        Q2Exp_CinAllowsVfs(const char *ext, bool is_blendo);
bool        Q2Exp_IsKmq2ModuleFilename(const char *filename);

int         Q2Exp_ZaeroMapSortKey(const char *stem);
int         Q2Exp_JuggernautMapSortKey(const char *stem);
bool        Q2Exp_IsJuggernautDmMap(const char *stem);

bool        Q2Exp_ParseWorldspawnMessage(const char *entstring, size_t len,
                                         char *out, size_t out_size);

uint16_t    Q2Exp_EntityStringCrc16(const char *entstring, size_t numentitychars);
bool        Q2Exp_ValidateExternalEntityString(const char *data, size_t len,
                                               unsigned num_models,
                                               char *err_buf, size_t err_size);
