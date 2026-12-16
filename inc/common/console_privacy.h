// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// History can load before all subsystems register their cvars. Some profiles
// also have to send "password" in userinfo, which CVAR_PRIVATE would prevent.
static inline bool Console_PrivateName(const char *name)
{
    size_t len = strlen(name), suffix = sizeof("_password") - 1;
    return !Q_stricmp(name, "password") || !Q_stricmp(name, "rcon_address") ||
           (len >= suffix && !Q_stricmp(name + len - suffix, "_password"));
}

bool Console_PrivateCvar(const cvar_t *var);
void Console_RegisterCvar(const cvar_t *var);
void Console_RedactValues(char *text);

// Byte offset into the original edit line, or -1 for a public line.
int Console_PrivateOffset(const char *line);
const char *Console_PublicCommand(const char *line);
void Console_MaskInput(char *line);
