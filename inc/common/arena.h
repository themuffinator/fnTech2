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

/*
 * Shared Quake 3 / KMQuake2 scripts/<name>.arena metadata parser and
 * levelshots/<map>.{png,jpg,tga,pcx} preview resolver.
 */

#pragma once

#include "shared/shared.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ARENA_MAX_ENTRIES   1024u

#define ARENA_TYPE_SP       BIT(0)
#define ARENA_TYPE_DM       BIT(1)
#define ARENA_TYPE_TEAM     BIT(2)
#define ARENA_TYPE_COOP     BIT(3)
#define ARENA_TYPE_CTF      BIT(4)
#define ARENA_TYPE_3TCTF    BIT(5)
#define ARENA_TYPE_DUEL     BIT(6)

typedef struct {
    char        map[MAX_QPATH];
    char        longname[MAX_QPATH];
    char        type_str[64];
    char        bots[128];
    unsigned    types;
    int         fraglimit;
} arena_info_t;

unsigned Arena_ParseTypeFlags(const char *type_str);
size_t Arena_FormatTypes(unsigned types, char *out, size_t out_size);
size_t Arena_ParseBuffer(const char *text, arena_info_t *entries, size_t max_entries, size_t *io_count);

#ifndef ARENA_NO_FS
void Arena_Reload(void);
void Arena_Shutdown(void);
size_t Arena_Count(void);
const arena_info_t *Arena_FindByMap(const char *mapname);
bool Arena_FindLevelshot(const char *mapname, char *out_path, size_t out_size);
#endif

#ifdef __cplusplus
}
#endif
