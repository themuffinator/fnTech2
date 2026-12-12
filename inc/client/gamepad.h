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

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool        active;
    float       move_forward;   // [-1, +1], +1 = forward
    float       move_side;      // [-1, +1], +1 = right
    float       look_yaw;       // [-1, +1], +1 = right
    float       look_pitch;     // [-1, +1], +1 = down (before invert_pitch)
    float       wheel_x;        // [-1, +1], +1 = right
    float       wheel_y;        // [-1, +1], +1 = down
    bool        wheel_active;
    bool        invert_pitch;
    float       yaw_speed;      // degrees per second at full deflection
    float       pitch_speed;    // degrees per second at full deflection
} in_gamepad_sample_t;

void IN_Gamepad_Init(void);
void IN_Gamepad_Shutdown(void);
void IN_Gamepad_Frame(void);
void IN_Gamepad_ResetState(void);
void IN_Gamepad_Sample(in_gamepad_sample_t *out);
void IN_Gamepad_Rumble(float low_freq, float high_freq, unsigned duration_ms);
void IN_Gamepad_PrintStatus(void);

#if USE_SDL
// Forward SDL joystick/gamepad events when SDL video driver owns SDL_PollEvent.
bool IN_Gamepad_HandleSDLEvent(const void *sdl_event);
#endif
