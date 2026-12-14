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

void        Q1_Loc_InitCvars(void);
void        Q1_Loc_Clear(void);
bool        Q1_Loc_ParseMemory(const char *text, size_t len);
bool        Q1_Loc_ParseLayers(const char *const *texts, const size_t *lens, size_t count);
bool        Q1_Loc_SanitizeLanguage(const char *lang, char *out, size_t out_sz);
int         Q1_Loc_BuildFileList(const char *lang, char out_paths[4][64]);
bool        Q1_Loc_LoadFromVFS(void);
const char *Q1_Loc_Lookup(const char *key);

/* Expand $key tokens (including optional positional {0}..{7} substitutions
 * separated by '\x1f' or passed explicitly via Q1_Loc_ExpandArgs).
 * Strings without '$' are copied verbatim. */
size_t      Q1_Loc_Expand(const char *src, char *dst, size_t dst_sz);
size_t      Q1_Loc_ExpandArgs(const char *src, const char *const *args, int argc,
                              char *dst, size_t dst_sz);
int         Q1_Loc_Count(void);

#ifdef __cplusplus
}
#endif
