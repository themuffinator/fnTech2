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

#include "common/game_profile.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A title is an installation/product family; a profile is one immutable engine
 * contract. The catalog is read-only and available before filesystem, Steam,
 * or renderer startup. Implementation lives in src/common/game_profile.cpp so
 * the engine, dedicated server, launcher, and unit tests all share one source
 * of truth.
 */
typedef struct fntech2_game_title_s {
    fntech2_title_id_t  id;
    const char          *key;
    const char          *display_name;
} fntech2_game_title_t;

unsigned Com_GameManagerTitleCount(void);
const fntech2_game_title_t *Com_GameManagerTitleAt(unsigned index);
const fntech2_game_title_t *Com_GameManagerTitleById(fntech2_title_id_t id);

unsigned Com_GameManagerProfileCount(void);
const fntech2_game_profile_t *Com_GameManagerProfileAt(unsigned index);
const fntech2_game_profile_t *Com_GameManagerFindProfile(const char *key);
unsigned Com_GameManagerTitleProfileCount(fntech2_title_id_t title);
const fntech2_game_profile_t *Com_GameManagerTitleProfileAt(
    fntech2_title_id_t title, unsigned index);

bool Com_GameManagerCanActivate(const fntech2_game_profile_t *profile);

const char *Com_GameManagerConfigFile(const fntech2_game_profile_t *profile,
                                      bool dedicated);
const char *Com_GameConfigFile(void);

/* Archive leaf names only (no path separators). */
bool Com_GameManagerAllowsPak(const fntech2_game_profile_t *profile,
                              const char *filename);
int Com_GameManagerComparePaks(const fntech2_game_profile_t *profile,
                               const char *left, const char *right);
bool Com_GameManagerInstallationMatches(const fntech2_game_profile_t *profile,
                                        unsigned markers);

/*
 * Ordered native game-module filename candidates for the supplied host
 * architecture ("x86", "x86_64", "x64", "i386", "arm64", "aarch64") and
 * library extension (".dll", ".so", ".dylib").
 * Returns true if candidate index produced a filename; false ends the list.
 * Destination is unchanged on failure.
 */
bool Com_GameManagerNativeModuleFilename(const fntech2_game_profile_t *profile,
                                         const char *architecture,
                                         const char *extension,
                                         unsigned candidate,
                                         char *destination,
                                         size_t capacity);

/*
 * Returns true when the supplied host architecture/extension can load the
 * profile's official retail game module directly.
 */
bool Com_GameManagerSupportsRetailNativeModule(
    const fntech2_game_profile_t *profile,
    const char *architecture,
    const char *extension);

/* Format a human-readable list of profile keys matched in a marker bitmask. */
void Com_GameManagerFormatMarkerProfiles(unsigned markers,
                                         char *destination,
                                         size_t capacity);

typedef enum fntech2_binary_arch_e {
    FNTECH2_ARCH_UNKNOWN = 0,
    FNTECH2_ARCH_X86,
    FNTECH2_ARCH_X64,
    FNTECH2_ARCH_ARM64,
    FNTECH2_ARCH_OTHER
} fntech2_binary_arch_t;

/*
 * Inspect a PE (Windows DLL/EXE) or ELF (Linux/BSD shared object) binary
 * header on disk to report its target CPU architecture without loading it.
 */
fntech2_binary_arch_t Com_ProbeBinaryArchitecture(const char *path);
const char *Com_BinaryArchName(fntech2_binary_arch_t arch);
bool Com_BinaryArchMatchesHost(fntech2_binary_arch_t arch,
                               const char *host_architecture);

#ifdef __cplusplus
}
#endif
