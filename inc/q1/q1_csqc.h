/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "q1/q1_defs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Clean-room isolated Client-Side QuakeC (EXT_CSQC) VM lifecycle */
bool Q1_CSQC_LoadFromMemory(const byte *raw, size_t len, const char *source_name);
bool Q1_CSQC_Init(void);
void Q1_CSQC_Shutdown(void);
bool Q1_CSQC_IsActive(void);
bool Q1_CSQC_Faulted(void);
void Q1_CSQC_InvalidatePics(void);

/* Per-frame view/HUD hook.
 * Returns true if CSQC ran cleanly; sets *out_draw_engine_sbar and
 * *out_draw_crosshair according to setproperty(VF_DRAWENGINESBAR / VF_DRAWCROSSHAIR). */
bool Q1_CSQC_UpdateView(int fb_width, int fb_height, bool not_menu,
                        bool *out_draw_engine_sbar, bool *out_draw_crosshair);

/* Standard EXT_CSQC / DP / FTE input event types for CSQC_InputEvent() */
#define Q1_IE_KEYDOWN       0
#define Q1_IE_KEYUP         1
#define Q1_IE_MOUSEDELTA    2
#define Q1_IE_MOUSEABS      3
#define Q1_IE_JOYAXIS       6

/* Optional CSQC event hooks */
bool Q1_CSQC_ConsoleCommand(const char *cmd);
bool Q1_CSQC_InputEvent(int evtype, float scanx, float chary, int devid);
void Q1_CSQC_ParseDamage(int armor, int blood, const vec3_t from);
bool Q1_CSQC_ParsePrint(const char *text, int level);

/* Diagnostics / headless unit-test inspection */
int  Q1_CSQC_DrawCallCount(void);
void Q1_CSQC_SetTestStat(int stat, int value);
void Q1_CSQC_SetTestStatString(int stat, const char *value);

#ifdef __cplusplus
}
#endif
