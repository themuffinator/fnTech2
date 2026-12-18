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

#ifndef RENDERER_BLENDO_LIGHTING_H
#define RENDERER_BLENDO_LIGHTING_H

#include "shared/shared.h"

// Blendo's default model shading and planar shadows. The static light
// rotates out of entity space to +X in world space. Its horizontal
// component, not the X/Z ratio, offsets each vertex by height above floor.
#define R_BLENDO_SHADE_GAIN 1.5f
#define R_BLENDO_SHADOW_ALPHA 0.4f

static inline float R_PlanarShadowSlope(bool blendo, const vec3_t normal)
{
    // Keep vertical projection on ramps to avoid grazing the receiver.
    return blendo && normal[0] == 0 && normal[1] == 0 && normal[2] != 0
        ? 0.70710678f : 0.0f;
}

#endif
