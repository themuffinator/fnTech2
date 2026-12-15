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

#include "nav_volume.hpp"
#include "bot_physics.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace fntech2::bot {

namespace {

constexpr size_t kMaxVolumeCells = 12288;

inline uint32_t SampleContents(const bot_world_bridge_t &bridge, const Vec3 &p) {
    if (!bridge.point_contents) {
        return 0u;
    }
    float a[3];
    p.ToArray(a);
    return bridge.point_contents(bridge.user_data, a);
}

inline bool TraceClearHull(const bot_world_bridge_t &bridge, const Vec3 &a, const Vec3 &b) {
    if (!bridge.trace) {
        return true;
    }
    const float mins[3] = {-14.0f, -14.0f, -14.0f};
    const float maxs[3] = {14.0f, 14.0f, 14.0f};
    float sa[3], sb[3];
    a.ToArray(sa);
    b.ToArray(sb);
    const bot_trace_t tr = bridge.trace(bridge.user_data, sa, mins, maxs, sb, -1, BOT_MASK_DEADSOLID);
    return !tr.startsolid && !tr.allsolid && tr.fraction >= 0.99f;
}

} // namespace

uint64_t NavVolumeGraph::PackCellKey(int32_t gx, int32_t gy, int32_t gz) {
    /* 21-bit signed biased coordinates -> fits cleanly in 64 bits */
    const uint64_t ux = static_cast<uint64_t>(gx + 1048576) & 0x1FFFFFu;
    const uint64_t uy = static_cast<uint64_t>(gy + 1048576) & 0x1FFFFFu;
    const uint64_t uz = static_cast<uint64_t>(gz + 1048576) & 0x1FFFFFu;
    return (ux << 42) | (uy << 21) | uz;
}

void NavVolumeGraph::PosToGrid(const Vec3 &pos, int32_t &gx, int32_t &gy, int32_t &gz) {
    gx = static_cast<int32_t>(std::floor(pos.x / kCellPitch));
    gy = static_cast<int32_t>(std::floor(pos.y / kCellPitch));
    gz = static_cast<int32_t>(std::floor(pos.z / kCellPitch));
}

void NavVolumeGraph::Clear() {
    cells_.clear();
    edges_.clear();
    keyToCell_.clear();
}

void NavVolumeGraph::RebuildLookup() {
    keyToCell_.clear();
    keyToCell_.reserve(cells_.size() * 2u);
    for (int32_t i = 0; i < static_cast<int32_t>(cells_.size()); ++i) {
        int32_t gx, gy, gz;
        PosToGrid(cells_[static_cast<size_t>(i)].center, gx, gy, gz);
        keyToCell_[PackCellKey(gx, gy, gz)] = i;
    }
}

void NavVolumeGraph::Build(const ExtractedBspGeometry &geom,
                           const bot_world_bridge_t &bridge,
                           const NavGroundMesh &ground,
                           int32_t groundNodeOffset,
                           std::vector<NavPortal> &outPortals) {
    Clear();

    auto tryAddCell = [&](int32_t gx, int32_t gy, int32_t gz, uint32_t expectedContents) -> int32_t {
        if (cells_.size() >= kMaxVolumeCells) {
            return -1;
        }
        const uint64_t key = PackCellKey(gx, gy, gz);
        auto it = keyToCell_.find(key);
        if (it != keyToCell_.end()) {
            return it->second;
        }
        const Vec3 center{
            (static_cast<float>(gx) + 0.5f) * kCellPitch,
            (static_cast<float>(gy) + 0.5f) * kCellPitch,
            (static_cast<float>(gz) + 0.5f) * kCellPitch
        };
        const uint32_t c = SampleContents(bridge, center);
        if (c & (BOT_MASK_DEADSOLID | BOT_MASK_HAZARD)) {
            return -1;
        }
        if (expectedContents == BOT_CONTENTS_WATER && !(c & BOT_CONTENTS_WATER)) {
            return -1;
        }
        if (!TraceClearHull(bridge, center, center)) {
            return -1;
        }

        NavVolumeCell cell{};
        cell.center = center;
        cell.halfSize = kCellPitch * 0.5f;
        cell.contents = (c & BOT_CONTENTS_WATER) ? BOT_CONTENTS_WATER : 0u;
        if (cell.contents & BOT_CONTENTS_WATER) {
            const uint32_t aboveC = SampleContents(bridge, center + Vec3{0.0f, 0.0f, kCellPitch * 0.75f});
            cell.isSurface = !(aboveC & BOT_MASK_WATER) && !(aboveC & BOT_MASK_DEADSOLID);
        }

        const int32_t idx = static_cast<int32_t>(cells_.size());
        cells_.push_back(cell);
        keyToCell_[key] = idx;
        return idx;
    };

    /* 1. Populate sparse cells inside every non-hazardous water brush volume */
    for (const ExtractedBrushVolume &vol : geom.waterVolumes) {
        if (vol.contents & BOT_MASK_HAZARD) {
            continue;
        }
        int32_t x0, y0, z0, x1, y1, z1;
        PosToGrid(vol.mins, x0, y0, z0);
        PosToGrid(vol.maxs, x1, y1, z1);
        for (int32_t gz = z0; gz <= z1; ++gz) {
            for (int32_t gy = y0; gy <= y1; ++gy) {
                for (int32_t gx = x0; gx <= x1; ++gx) {
                    tryAddCell(gx, gy, gz, BOT_CONTENTS_WATER);
                }
            }
        }
    }

    /* 2. Add sparse open-air ceiling layer above ground polygons (for flying monsters) */
    for (size_t pi = 0; pi < ground.polys.size() && cells_.size() < kMaxVolumeCells; pi += 2) {
        const NavPoly &poly = ground.polys[pi];
        if (poly.flags & (kPolyFlagLava | kPolyFlagSlime)) {
            continue;
        }
        /* Sample one or two air tiers at +96u and +192u if open sky/room clearance exists */
        for (int tier = 1; tier <= 2; ++tier) {
            const Vec3 airPos = poly.center + Vec3{0.0f, 0.0f, 96.0f * static_cast<float>(tier)};
            int32_t gx, gy, gz;
            PosToGrid(airPos, gx, gy, gz);
            tryAddCell(gx, gy, gz, 0u);
        }
    }

    if (cells_.empty()) {
        return;
    }

    /* 3. Connect 6-axial + verified planar/3D neighbors using 9 positive half-space
     *    offsets so each undirected neighbor pair performs only ONE symmetric hull trace. */
    static constexpr int32_t kHalfDirs[9][3] = {
        { 1,  0,  0}, { 0,  1,  0}, { 0,  0,  1},
        { 1,  1,  0}, { 1, -1,  0},
        { 1,  0,  1}, {-1,  0,  1}, { 0,  1,  1}, { 0, -1,  1}
    };

    const size_t nCells = cells_.size();
    std::vector<std::vector<NavVolumeEdge>> adj(nCells);
    size_t totalEdges = 0;

    for (int32_t ci = 0; ci < static_cast<int32_t>(nCells); ++ci) {
        const NavVolumeCell &cell = cells_[static_cast<size_t>(ci)];
        int32_t gx, gy, gz;
        PosToGrid(cell.center, gx, gy, gz);

        for (const auto &d : kHalfDirs) {
            auto it = keyToCell_.find(PackCellKey(gx + d[0], gy + d[1], gz + d[2]));
            if (it == keyToCell_.end()) {
                continue;
            }
            const int32_t neiIdx = it->second;
            const NavVolumeCell &nei = cells_[static_cast<size_t>(neiIdx)];
            if (!TraceClearHull(bridge, cell.center, nei.center)) {
                continue;
            }
            const float dist = Dist(cell.center, nei.center);
            /* Slight extra cost when transitioning water <-> open air */
            const float cost = (cell.contents != nei.contents) ? (dist * 1.35f) : dist;
            adj[static_cast<size_t>(ci)].push_back(NavVolumeEdge{groundNodeOffset + neiIdx, cost});
            adj[static_cast<size_t>(neiIdx)].push_back(NavVolumeEdge{groundNodeOffset + ci, cost});
            totalEdges += 2u;
        }
    }

    edges_.reserve(totalEdges);
    for (size_t ci = 0; ci < nCells; ++ci) {
        NavVolumeCell &cell = cells_[ci];
        cell.firstNeighbor = static_cast<uint32_t>(edges_.size());
        const auto &list = adj[ci];
        edges_.insert(edges_.end(), list.begin(), list.end());
        cell.neighborCount = static_cast<uint16_t>(list.size());
    }

    /* 4. Certify surface water-jump exits (Volume -> Ground) & water entries (Ground -> Volume) */
    std::vector<int32_t> nearbyPolys;
    nearbyPolys.reserve(64);

    for (int32_t ci = 0; ci < static_cast<int32_t>(cells_.size()); ++ci) {
        const NavVolumeCell &cell = cells_[static_cast<size_t>(ci)];
        if (!(cell.contents & BOT_CONTENTS_WATER) || !cell.isSurface) {
            continue;
        }

        const Vec3 qMin = cell.center - Vec3{88.0f, 88.0f, 32.0f};
        const Vec3 qMax = cell.center + Vec3{88.0f, 88.0f, 64.0f};
        ground.spatialGrid.QueryBox2D(qMin, qMax, nearbyPolys);
        std::sort(nearbyPolys.begin(), nearbyPolys.end());
        nearbyPolys.erase(std::unique(nearbyPolys.begin(), nearbyPolys.end()), nearbyPolys.end());

        int exitsForCell = 0;
        for (int32_t pi : nearbyPolys) {
            if (exitsForCell >= 2) {
                break;
            }
            const NavPoly &poly = ground.polys[static_cast<size_t>(pi)];
            if (poly.flags & (kPolyFlagLava | kPolyFlagSlime)) {
                continue;
            }

            const Vec3 ledgePt = ClosestPointOnPoly(poly, cell.center);
            const WaterExitProof exitProof = ProveWaterJumpExit(bridge, cell.center, ledgePt);
            if (!exitProof.feasible) {
                continue;
            }

            const int32_t volNode = groundNodeOffset + ci;

            /* Certified WaterExit: Volume -> Ground */
            NavPortal exitP{};
            exitP.fromNode = volNode;
            exitP.toNode = pi;
            exitP.type = PortalType::WaterExit;
            exitP.flags = kPortalFlagNone;
            exitP.start = exitProof.waterPoint;
            exitP.apex = (exitProof.waterPoint + exitProof.ledgePoint) * 0.5f + Vec3{0.0f, 0.0f, 20.0f};
            exitP.end = exitProof.ledgePoint;
            exitP.normal = exitProof.facingDir;
            exitP.cost = Dist(exitProof.waterPoint, exitProof.ledgePoint) * 1.4f + 24.0f;
            exitP.jumpHeight = std::max(0.0f, exitProof.ledgePoint.z - exitProof.waterPoint.z);
            outPortals.push_back(exitP);

            /* Paired WaterEntry: Ground -> Volume */
            NavPortal entryP{};
            entryP.fromNode = pi;
            entryP.toNode = volNode;
            entryP.type = PortalType::WaterEntry;
            entryP.flags = kPortalFlagNone;
            entryP.start = exitProof.ledgePoint;
            entryP.apex = exitProof.ledgePoint;
            entryP.end = exitProof.waterPoint;
            entryP.normal = -exitProof.facingDir;
            entryP.cost = Dist(exitProof.ledgePoint, exitProof.waterPoint) * 1.2f + 12.0f;
            entryP.dropHeight = std::max(0.0f, exitProof.ledgePoint.z - exitProof.waterPoint.z);
            outPortals.push_back(entryP);

            ++exitsForCell;
        }
    }
}

int32_t NavVolumeGraph::FindNearestCell(const Vec3 &pos, float maxRadius, bool waterOnly) const {
    if (cells_.empty()) {
        return kInvalidNode;
    }
    const float r = (maxRadius > 0.0f) ? maxRadius : 160.0f;
    const float rSq = r * r;
    const int32_t stepRange = std::max(1, static_cast<int32_t>(std::ceil(r / kCellPitch)));

    int32_t cx, cy, cz;
    PosToGrid(pos, cx, cy, cz);

    int32_t best = kInvalidNode;
    float bestDistSq = std::numeric_limits<float>::max();

    const uint64_t side = static_cast<uint64_t>(stepRange) * 2u + 1u;
    const uint64_t gridProbes = side * side * side;
    if (cells_.size() <= gridProbes) {
        for (size_t i = 0; i < cells_.size(); ++i) {
            const NavVolumeCell &cell = cells_[i];
            if (waterOnly && !(cell.contents & BOT_CONTENTS_WATER)) {
                continue;
            }
            const float d2 = DistSq(pos, cell.center);
            if (d2 <= rSq && d2 < bestDistSq) {
                bestDistSq = d2;
                best = static_cast<int32_t>(i);
            }
        }
        return best;
    }

    for (int32_t dz = -stepRange; dz <= stepRange; ++dz) {
        for (int32_t dy = -stepRange; dy <= stepRange; ++dy) {
            for (int32_t dx = -stepRange; dx <= stepRange; ++dx) {
                auto it = keyToCell_.find(PackCellKey(cx + dx, cy + dy, cz + dz));
                if (it == keyToCell_.end()) {
                    continue;
                }
                const NavVolumeCell &cell = cells_[static_cast<size_t>(it->second)];
                if (waterOnly && !(cell.contents & BOT_CONTENTS_WATER)) {
                    continue;
                }
                const float d2 = DistSq(pos, cell.center);
                if (d2 <= rSq && d2 < bestDistSq) {
                    bestDistSq = d2;
                    best = it->second;
                }
            }
        }
    }
    return best;
}

} // namespace fntech2::bot
