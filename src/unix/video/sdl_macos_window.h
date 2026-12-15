/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors
Copyright (C) 2026 FnQL / fnTech3 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.

Adapted from fnTech3 (https://github.com/themuffinator/fnTech3).
===========================================================================
*/

#pragma once

#include <stdbool.h>

typedef struct SDL_Window SDL_Window;

#ifdef __cplusplus
extern "C" {
#endif

/*
 * SDL 3.x does not expose Cocoa frame insets through SDL_GetWindowBordersSize.
 * Query the live NSWindow so window placement follows the current style and
 * display scale without hard-coded title-bar dimensions.
 */
bool FNTECH2_MacGetWindowBordersSize(SDL_Window *window,
                                     int *top, int *left,
                                     int *bottom, int *right);

#ifdef __cplusplus
}
#endif
