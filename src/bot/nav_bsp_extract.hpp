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

#include "nav_types.hpp"

#include <cstdint>
#include <vector>

namespace fntech2::bot {

struct ExtractedBrushVolume {
    Vec3        mins{};
    Vec3        maxs{};
    uint32_t    contents = 0;
    Vec3        primaryNormal{}; /* face normal hint for ladders */
};

struct ExtractedBspGeometry {
    /* Recast-space vertices (3 floats/vert) & triangle indices (3 ints/tri) for static world */
    std::vector<float>                  rcVerts;
    std::vector<int>                    rcTris;
    float                               rcBMin[3]{};
    float                               rcBMax[3]{};

    /* Q2-space bounds & tagged non-solid/special volumes */
    Vec3                                worldMins{};
    Vec3                                worldMaxs{};
    std::vector<ExtractedBrushVolume>   waterVolumes;
    std::vector<ExtractedBrushVolume>   slimeVolumes;
    std::vector<ExtractedBrushVolume>   lavaVolumes;
    std::vector<ExtractedBrushVolume>   ladderVolumes;

    /* Parsed entity records and inline bmodel bounds */
    std::vector<MapEntityRecord>        entities;
    std::vector<bot_bsp_submodel_t>     submodels;

    uint64_t                            geometryHash = 0;
};

/* Parse Quake II BSP entity lump text into structured records */
void ParseBspEntities(const char *entityString, std::vector<MapEntityRecord> &outEntities);

/* Compute deterministic 64-bit cache hash from BSP metadata without clipping windings. */
uint64_t ComputeBspGeometryHash(const bot_bsp_world_view_t &world);

/*
 * Convert worldspawn BSP brushes (model_index == 0) into watertight Recast
 * triangles via exact convex half-space clipping, extract water/slime/lava/ladder
 * volumes, parse entities, and compute a deterministic 64-bit cache hash.
 */
bool ExtractBspCollisionGeometry(const bot_bsp_world_view_t &world,
                                 ExtractedBspGeometry &outGeom);

} // namespace fntech2::bot
