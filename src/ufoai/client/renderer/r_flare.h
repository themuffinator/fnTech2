/* Adapted for fnTech2 from UFO: Alien Invasion 2.5 (https://github.com/ufoaiorg/ufoai, GPL-2.0-or-later). */
#pragma once
#include "../../ufoai_platform.h"


namespace ufoai {

void R_CreateSurfaceFlare(mBspSurface_t* surf);
void R_DrawFlareSurfaces(const mBspSurfaces_t* surfs, glElementIndex_t* indexPtr);

} // namespace ufoai
