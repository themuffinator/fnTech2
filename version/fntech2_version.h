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

#ifndef FNTECH2_VERSION_H
#define FNTECH2_VERSION_H

#define FNTECH2_PROJECT_NAME "fnTech2"
#define FNTECH2_PROJECT_NAME_SHORT "fnTech2"
#define FNTECH2_DISPLAY_NAME "fnTech2"
#define FNTECH2_COMPATIBILITY_TARGET "Quake, Quake Rerelease, QuakeWorld, Hexen II, HexenWorld, Quake II (retail, mission packs, demos, Q2Test, and KMQuake2 / Lazarus), Quake II Rerelease, Gravity Bone, Thirty Flights of Loving, AQtion, D-Day: Normandy, Paintball 2, Kingpin: Life of Crime, SiN / SiN Gold, Heretic II, Daikatana, Anachronox, UFO: Alien Invasion, and Soldier of Fortune"

/* Canonical release version. Published versions use MAJOR.MINOR.PATCH;
 * TWEAK stays zero and CI run/commit identity lives in the release manifest. */
#define FNTECH2_VERSION_MAJOR 0
#define FNTECH2_VERSION_MINOR 1
#define FNTECH2_VERSION_PATCH 0
#define FNTECH2_VERSION_TWEAK 0

#define FNTECH2_VERSION_STRING "0.1.0"

#define FNTECH2_TAG_PREFIX "v"

#define FNTECH2_ARTIFACT_PREFIX "fntech2"
#define FNTECH2_EXECUTABLE_BASENAME "fntech2"

#define FNTECH2_WINDOWS_FILE_VERSION 0,1,0,0
#define FNTECH2_WINDOWS_PRODUCT_VERSION 0,1,0,0

#define FNTECH2_VERSION_BUILD FNTECH2_VERSION_TWEAK

#endif
