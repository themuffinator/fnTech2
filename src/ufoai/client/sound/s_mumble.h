/* Adapted for fnTech2 from UFO: Alien Invasion 2.5 (https://github.com/ufoaiorg/ufoai, GPL-2.0-or-later). */
#pragma once
#include "../../ufoai_platform.h"


namespace ufoai {

void S_MumbleInit (void);
void S_MumbleLink (void);
void S_MumbleUnlink (void);
void S_MumbleUpdate (const vec3_t origin, const vec3_t forward, const vec3_t right, const vec3_t up);

} // namespace ufoai
