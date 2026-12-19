/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#ifndef CLIENT_MUMBLE_LINK_H
#define CLIENT_MUMBLE_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Convert Quake right-handed Z-up units (1 unit ~= 0.0254 m) into Mumble
 * left-handed Y-up meters (for position) or unit vectors (for front/top). */
void MumbleLink_ConvertPosition(const float q_pos[3], float out_mumble[3]);
void MumbleLink_ConvertDirection(const float q_dir[3], float out_mumble[3]);

#ifndef FNTECH2_MUMBLE_LINK_PURE_ONLY
void MumbleLink_Init(void);
void MumbleLink_Shutdown(void);
void MumbleLink_Update(const float origin[3],
                       const float forward[3],
                       const float up[3],
                       const char *identity,
                       const char *context);
#endif

#ifdef __cplusplus
}
#endif

#endif /* CLIENT_MUMBLE_LINK_H */
