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

#pragma once

#include "shared/shared.h"
#include "common/cvar.h"

// Registers a bidirectional synchronization link between two cvars.
// When either cvar changes, the other is updated (FROM_CODE) without recursion.
// If on_change is non-NULL, it is invoked with `primary` whenever either changes.
void R_CvarSync_Register(cvar_t *primary, cvar_t *alias, xchanged_t on_change);

// Removes a previously registered link between `primary` and `alias`.
// Restores a cvar's original changed callback once no links reference it.
void R_CvarSync_Unregister(cvar_t *primary, cvar_t *alias);

// Removes all currently registered sync links and clears their changed callbacks.
// Must be called when shutting down a renderer backend before switching backends.
void R_CvarSync_ClearAll(void);

// Registers bidirectional sync across all shared OpenGL/Vulkan/canonical cvars
// so runtime settings and menu controls work identically in both backends.
void R_RegisterSharedCvarSync(bool vulkan_active);
