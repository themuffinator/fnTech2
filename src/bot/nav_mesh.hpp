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
#include "nav_types.hpp"

#include <cstdint>
#include <vector>

namespace fntech2::bot {

struct NavHullSpec {
    float radius = 16.0f;
    float standHeight = 56.0f;
    float crouchHeight = 28.0f;
    float stepHeight = 18.0f;
    float maxSlopeDeg = 45.5f;
    bool  allowCrouch = true;
};

NavHullSpec GetHullSpec(NavHull hull);
NavHull SelectHullForSize(float radius, float height);

/* 2D spatial hash grid for O(1) average point-to-polygon lookup */
class PolySpatialGrid {
public:
    void Build(const std::vector<NavPoly> &polys, float cellSize = 128.0f);
    void Clear();

    /* Query polygon indices overlapping [mins..maxs] in XY */
    void QueryBox2D(const Vec3 &mins, const Vec3 &maxs,
                    std::vector<int32_t> &outPolys) const;

    /* Find closest polygon to point within XY radius and Z window [p.z - minH, p.z + maxH] */
    int32_t FindNearestPoly(const std::vector<NavPoly> &polys,
                            const Vec3 &pos,
                            float radius,
                            float minHeight,
                            float maxHeight,
                            uint16_t requiredFlags = 0,
                            uint16_t forbiddenFlags = 0,
                            Vec3 *outClosestPoint = nullptr) const;

    bool IsEmpty() const { return cells_.empty(); }

private:
    struct CellRange {
        uint32_t first = 0;
        uint32_t count = 0;
    };

    float cellSize_ = 128.0f;
    float invCellSize_ = 1.0f / 128.0f;
    Vec3  origin_{};
    int32_t gridW_ = 0;
    int32_t gridH_ = 0;
    std::vector<CellRange> cells_;
    std::vector<int32_t> polyIndices_;
};

struct NavGroundMesh {
    NavHull                         hull = NavHull::Player;
    std::vector<NavPoly>            polys;
    std::vector<NavPolyNeighbor>    neighbors;
    PolySpatialGrid                 spatialGrid;

    void Clear() {
        polys.clear();
        neighbors.clear();
        spatialGrid.Clear();
    }

    bool Empty() const { return polys.empty(); }
};

bool PointInPoly2D(const NavPoly &poly, float x, float y);
Vec3 ClosestPointOnPoly(const NavPoly &poly, const Vec3 &p);

/*
 * Bake a ground polygon navmesh for the requested hull directly from extracted
 * BSP worldspawn collision geometry using Recast, tagging crouch/water/slime/lava
 * areas, computing rim/overhang clearance penalties, and building a spatial grid.
 */
bool BuildGroundNavMesh(const ExtractedBspGeometry &geom,
                        const bot_world_bridge_t &bridge,
                        NavHull hull,
                        NavGroundMesh &outMesh);

} // namespace fntech2::bot
