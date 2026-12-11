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

#include "nav_bsp_extract.hpp"
#include "nav_mesh.hpp"
#include "nav_types.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace fntech2::bot {

/*
 * Lightweight sparse 3D volumetric navigation graph covering water volumes
 * (swimming actors + water-exit transitions) and open-air columns (flying actors).
 */
class NavVolumeGraph {
public:
    static constexpr float kCellPitch = 48.0f;

    void Clear();

    void Build(const ExtractedBspGeometry &geom,
               const bot_world_bridge_t &bridge,
               const NavGroundMesh &ground,
               int32_t groundNodeOffset,
               std::vector<NavPortal> &outPortals);

    void RebuildLookup();

    int32_t FindNearestCell(const Vec3 &pos, float maxRadius, bool waterOnly) const;

    const std::vector<NavVolumeCell> &Cells() const { return cells_; }
    std::vector<NavVolumeCell> &Cells() { return cells_; }
    const std::vector<NavVolumeEdge> &Edges() const { return edges_; }
    std::vector<NavVolumeEdge> &Edges() { return edges_; }

    bool Empty() const { return cells_.empty(); }

private:
    static uint64_t PackCellKey(int32_t gx, int32_t gy, int32_t gz);
    static void PosToGrid(const Vec3 &pos, int32_t &gx, int32_t &gy, int32_t &gz);

    std::vector<NavVolumeCell>              cells_;
    std::vector<NavVolumeEdge>              edges_;
    std::unordered_map<uint64_t, int32_t>   keyToCell_;
};

} // namespace fntech2::bot
