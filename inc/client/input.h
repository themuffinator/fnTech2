/*
Copyright (C) 1997-2001 Id Software, Inc.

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

#include "client/input_policy.h"

//
// input.h -- external (non-keyboard) input devices and shared pointer policy
//

void IN_Frame(void);
void IN_Activate(void);
void IN_WarpMouse(int x, int y);

in_pointer_owner_t IN_GetPointerOwner(void);
in_pointer_mode_t  IN_GetPointerMode(void);
void IN_NotifyPointerWindowState(bool in_window);
void IN_SetRetainedCursorDrawn(bool drawn);
bool IN_IsPointerInWindow(void);

void CL_ResetInputState(void);
void CL_ResetMouseInputState(uint32_t aux_mask);
void CL_ClearKeyCommandInputState(void);
void CL_RemoveKeyCommandInputSource(int key);
void CL_SuspendUsercmdInputSampling(void);

void IN_RecordMouseCoalesceBatch(uint32_t raw_reports, uint32_t coalesced_batches, uint64_t now_us);
void IN_GetMouseCoalesceStats(in_mouse_coalesce_stats_t *out);
void IN_LateLook_ApplyToView(float viewangles[3], float delta_pitch_offset, bool allow_presentation);
