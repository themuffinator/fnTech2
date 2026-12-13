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
 * Heretic II client subsystem:
 *   - Third-person damped camera (cl_camera_dampfactor, cl_camera_viewmax,
 *     cl_camera_fpmode) with BSP wall-collision trace
 *   - Clean-room Heretic II Client Effects renderer (FX_* torches, spells,
 *     shrines, mist, ripples, teleports, blood/gibs using real .sp2/.fm assets)
 *   - Native Heretic II HUD bytecode interpreter (bar/gbar/am/arm/pici/xc/hnum)
 *   - Proportional .fnt bitmap font and tiled .bk fullscreen background renderer
 *   - Heretic II action bindings (+action, +defend, +creep, +quickturn,
 *     +inventory, +lookaround, defprev/defnext, bind_double, bind_command)
 */

#pragma once

#include "shared/shared.h"
#include "shared/heretic2_game.h"

#ifdef __cplusplus
extern "C" {
#endif

void H2_CL_Init(void);
void H2_CL_Shutdown(void);
void H2_CL_RegisterMedia(void);
void H2_CL_ClearState(void);

/* Apply Heretic II third-person damped camera (called from CL_CalcViewValues). */
void H2_CL_ApplyThirdPersonCamera(void);

/* Parse a bridged TE_LIGHTNING Heretic II Client Effect packet. */
void H2_CL_ParseEffectBridge(int entity1, int entity2, const vec3_t pos1, const vec3_t pos2);

/* Emit active Heretic II Client Effects into the refresh scene. */
void H2_CL_AddEffects(void);

/* Draw Heretic II's native CS_STATUSBAR HUD (returns true if handled). */
bool H2_CL_DrawHUD(vrect_t hud_vrect, const player_state_t *ps);

/* Draw a Heretic II .bk tiled fullscreen background (e.g. book/Back/b_conback8.bk). */
bool H2_CL_DrawBK(const char *bk_path, int x, int y, int w, int h);

/* Draw a string with Heretic II's proportional .fnt bitmap font. */
void H2_CL_DrawFNTString(int x, int y, const char *text, color_t color, float scale);

#ifdef __cplusplus
}
#endif
