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

#include "nav_mesh.hpp"

#include "Recast.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>

namespace fntech2::bot {

namespace {

/* Custom Recast area IDs (1..62; 63 is RC_WALKABLE_AREA, 0 is RC_NULL_AREA) */
constexpr uint8_t kRcAreaCrouch = 1;
constexpr uint8_t kRcAreaWater  = 2;
constexpr uint8_t kRcAreaSlime  = 3;
constexpr uint8_t kRcAreaLava   = 4;

struct RcHeightfieldDeleter {
    void operator()(rcHeightfield *p) const { rcFreeHeightField(p); }
};
struct RcCompactDeleter {
    void operator()(rcCompactHeightfield *p) const { rcFreeCompactHeightfield(p); }
};
struct RcContourDeleter {
    void operator()(rcContourSet *p) const { rcFreeContourSet(p); }
};
struct RcPolyMeshDeleter {
    void operator()(rcPolyMesh *p) const { rcFreePolyMesh(p); }
};

/* Mark compact spans inside an axis-aligned Q2 volume with a custom Recast area */
void MarkQ2VolumeArea(rcContext &ctx,
                      rcCompactHeightfield &chf,
                      const std::vector<ExtractedBrushVolume> &vols,
                      uint8_t areaId,
                      float zExpand = 8.0f) {
    for (const ExtractedBrushVolume &v : vols) {
        float bmin[3], bmax[3];
        bmin[0] = v.mins.x;
        bmin[1] = v.mins.z - zExpand;
        bmin[2] = -v.maxs.y;
        bmax[0] = v.maxs.x;
        bmax[1] = v.maxs.z + zExpand;
        bmax[2] = -v.mins.y;
        rcMarkBoxArea(&ctx, bmin, bmax, areaId, chf);
    }
}

uint16_t AreaIdToPolyFlags(uint8_t area) {
    switch (area) {
    case kRcAreaCrouch: return kPolyFlagWalk | kPolyFlagCrouch;
    case kRcAreaWater:  return kPolyFlagWalk | kPolyFlagWater;
    case kRcAreaSlime:  return kPolyFlagWalk | kPolyFlagSlime;
    case kRcAreaLava:   return kPolyFlagWalk | kPolyFlagLava;
    default:            return kPolyFlagWalk;
    }
}

bool ProbeRimEdge(const bot_world_bridge_t &bridge,
                  const Vec3 &edgeA,
                  const Vec3 &edgeB,
                  const Vec3 &polyCenter) {
    if (!bridge.trace) {
        return false;
    }
    const Vec3 mid = (edgeA + edgeB) * 0.5f;
    Vec3 edgeDir = (edgeB - edgeA).Normalized2D();
    if (edgeDir.Length2DSq() < 1e-4f) {
        return false;
    }
    /* Outward normal perpendicular to edge pointing away from polyCenter */
    Vec3 outNormal{edgeDir.y, -edgeDir.x, 0.0f};
    if (outNormal.Dot(mid - polyCenter) < 0.0f) {
        outNormal = -outNormal;
    }

    const Vec3 probeTop = mid + outNormal * 24.0f + Vec3{0.0f, 0.0f, 12.0f};
    const Vec3 probeBot = probeTop - Vec3{0.0f, 0.0f, 96.0f};
    float s[3], e[3];
    probeTop.ToArray(s);
    probeBot.ToArray(e);
    const float zero[3] = {0.0f, 0.0f, 0.0f};

    /* First check if a wall stands immediately outside the edge (walls are NOT rims!) */
    const Vec3 wallStart = mid + Vec3{0.0f, 0.0f, 20.0f};
    const Vec3 wallEnd = wallStart + outNormal * 24.0f;
    float ws[3], we[3];
    wallStart.ToArray(ws);
    wallEnd.ToArray(we);
    const bot_trace_t wallTr = bridge.trace(bridge.user_data, ws, zero, zero, we, -1, BOT_MASK_DEADSOLID);
    if (wallTr.startsolid || wallTr.fraction < 0.75f) {
        return false; /* protected by a wall or railing */
    }

    const bot_trace_t downTr = bridge.trace(bridge.user_data, s, zero, zero, e, -1, BOT_MASK_DEADSOLID);
    if (downTr.startsolid) {
        return false;
    }
    if (downTr.fraction >= 1.0f) {
        return true; /* open drop > 84u */
    }
    const float drop = mid.z - downTr.endpos[2];
    if (drop > kStepSize + 8.0f) {
        return true; /* drop deeper than step height */
    }
    if (bridge.point_contents) {
        float lp[3] = {downTr.endpos[0], downTr.endpos[1], downTr.endpos[2] + 4.0f};
        if (bridge.point_contents(bridge.user_data, lp) & BOT_MASK_HAZARD) {
            return true; /* adjacent to lava/slime */
        }
    }
    return false;
}

} // namespace

NavHullSpec GetHullSpec(NavHull hull) {
    switch (hull) {
    case NavHull::MediumMonster:
        return {24.0f, 64.0f, 64.0f, 18.0f, 45.5f, false};
    case NavHull::LargeMonster:
        return {48.0f, 96.0f, 96.0f, 18.0f, 45.5f, false};
    case NavHull::Player:
    default:
        return {16.0f, 56.0f, 28.0f, 18.0f, 45.5f, true};
    }
}

NavHull SelectHullForSize(float radius, float height) {
    if (radius > 30.0f || height > 76.0f) {
        return NavHull::LargeMonster;
    }
    if (radius > 19.0f || height > 60.0f) {
        return NavHull::MediumMonster;
    }
    return NavHull::Player;
}

bool PointInPoly2D(const NavPoly &poly, float x, float y) {
    if (poly.vertCount < 3) {
        return false;
    }
    bool hasPos = false;
    bool hasNeg = false;
    for (uint8_t i = 0; i < poly.vertCount; ++i) {
        const Vec3 &a = poly.verts[i];
        const Vec3 &b = poly.verts[(i + 1) % poly.vertCount];
        const float cross = (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
        if (cross > 1e-3f) hasPos = true;
        if (cross < -1e-3f) hasNeg = true;
        if (hasPos && hasNeg) {
            return false;
        }
    }
    return true;
}

Vec3 ClosestPointOnPoly(const NavPoly &poly, const Vec3 &p) {
    if (PointInPoly2D(poly, p.x, p.y)) {
        return {p.x, p.y, poly.center.z};
    }
    Vec3 best = poly.center;
    float bestDistSq = std::numeric_limits<float>::max();
    for (uint8_t i = 0; i < poly.vertCount; ++i) {
        const Vec3 &a = poly.verts[i];
        const Vec3 &b = poly.verts[(i + 1) % poly.vertCount];
        const Vec3 c = ClosestPointOnSegment(p, a, b);
        const float d2 = Dist2DSq(p, c);
        if (d2 < bestDistSq) {
            bestDistSq = d2;
            best = c;
        }
    }
    return best;
}

void PolySpatialGrid::Clear() {
    cells_.clear();
    polyIndices_.clear();
    gridW_ = 0;
    gridH_ = 0;
}

bool PolySpatialGrid::Build(const std::vector<NavPoly> &polys, float cellSize) {
    Clear();
    if (polys.empty()) {
        return true;
    }
    if (!std::isfinite(cellSize)) {
        cellSize = 128.0f;
    }
    cellSize_ = std::max(32.0f, cellSize);

    Vec3 bmin{1e30f, 1e30f, 1e30f};
    Vec3 bmax{-1e30f, -1e30f, -1e30f};
    for (const NavPoly &p : polys) {
        if (!std::isfinite(p.mins.x) || !std::isfinite(p.mins.y) ||
            !std::isfinite(p.maxs.x) || !std::isfinite(p.maxs.y) ||
            p.mins.x > p.maxs.x || p.mins.y > p.maxs.y) {
            return false;
        }
        bmin.x = std::min(bmin.x, p.mins.x);
        bmin.y = std::min(bmin.y, p.mins.y);
        bmax.x = std::max(bmax.x, p.maxs.x);
        bmax.y = std::max(bmax.y, p.maxs.y);
    }

    const double spanX = static_cast<double>(bmax.x) - static_cast<double>(bmin.x);
    const double spanY = static_cast<double>(bmax.y) - static_cast<double>(bmin.y);
    if (!std::isfinite(spanX) || !std::isfinite(spanY) || spanX < 0.0 || spanY < 0.0) {
        return false;
    }

    /* Scale cellSize_ up when map extents exceed 255 cells so polygons outside
     * 255 * cellSize never pile into the far-edge cell. */
    const double maxSpan = std::max(spanX, spanY);
    if (maxSpan > 255.0 * static_cast<double>(cellSize_)) {
        const double scaled = std::ceil(maxSpan / 255.0);
        if (!std::isfinite(scaled) || scaled > 1e12) {
            return false;
        }
        cellSize_ = static_cast<float>(scaled);
    }
    invCellSize_ = 1.0f / cellSize_;

    origin_ = bmin;
    gridW_ = std::max(1, std::min(256, static_cast<int32_t>(std::ceil(spanX * invCellSize_)) + 1));
    gridH_ = std::max(1, std::min(256, static_cast<int32_t>(std::ceil(spanY * invCellSize_)) + 1));

    const size_t cellCount = static_cast<size_t>(gridW_) * static_cast<size_t>(gridH_);
    cells_.assign(cellCount, CellRange{});

    auto cellCoord = [&](float v, float org, int32_t limit) -> int32_t {
        return ClampInt(static_cast<int32_t>(std::floor((v - org) * invCellSize_)), 0, limit - 1);
    };

    /* Pass 1: count entries per cell with a 64-bit cap to prevent 32-bit cursor
     * overflow or unbounded allocations on adversarial nav files. */
    constexpr uint64_t kMaxGridEntries = 16ull * 1024ull * 1024ull;
    uint64_t totalEntries = 0;
    for (const NavPoly &p : polys) {
        const int32_t x0 = cellCoord(p.mins.x, origin_.x, gridW_);
        const int32_t x1 = cellCoord(p.maxs.x, origin_.x, gridW_);
        const int32_t y0 = cellCoord(p.mins.y, origin_.y, gridH_);
        const int32_t y1 = cellCoord(p.maxs.y, origin_.y, gridH_);
        const uint64_t addCount = static_cast<uint64_t>(x1 - x0 + 1) * static_cast<uint64_t>(y1 - y0 + 1);
        if (addCount > kMaxGridEntries - totalEntries) {
            Clear();
            return false;
        }
        totalEntries += addCount;
        for (int32_t y = y0; y <= y1; ++y) {
            for (int32_t x = x0; x <= x1; ++x) {
                ++cells_[static_cast<size_t>(y * gridW_ + x)].count;
            }
        }
    }

    /* Prefix sum */
    uint32_t cursor = 0;
    for (CellRange &r : cells_) {
        r.first = cursor;
        cursor += r.count;
        r.count = 0;
    }
    polyIndices_.resize(static_cast<size_t>(totalEntries));

    /* Pass 2: scatter polygon indices */
    for (int32_t pi = 0; pi < static_cast<int32_t>(polys.size()); ++pi) {
        const NavPoly &p = polys[static_cast<size_t>(pi)];
        const int32_t x0 = cellCoord(p.mins.x, origin_.x, gridW_);
        const int32_t x1 = cellCoord(p.maxs.x, origin_.x, gridW_);
        const int32_t y0 = cellCoord(p.mins.y, origin_.y, gridH_);
        const int32_t y1 = cellCoord(p.maxs.y, origin_.y, gridH_);
        for (int32_t y = y0; y <= y1; ++y) {
            for (int32_t x = x0; x <= x1; ++x) {
                CellRange &r = cells_[static_cast<size_t>(y * gridW_ + x)];
                polyIndices_[r.first + r.count++] = pi;
            }
        }
    }
    return true;
}

void PolySpatialGrid::QueryBox2D(const Vec3 &mins, const Vec3 &maxs,
                                 std::vector<int32_t> &outPolys) const {
    outPolys.clear();
    if (cells_.empty()) {
        return;
    }
    const int32_t x0 = ClampInt(static_cast<int32_t>(std::floor((mins.x - origin_.x) * invCellSize_)), 0, gridW_ - 1);
    const int32_t x1 = ClampInt(static_cast<int32_t>(std::floor((maxs.x - origin_.x) * invCellSize_)), 0, gridW_ - 1);
    const int32_t y0 = ClampInt(static_cast<int32_t>(std::floor((mins.y - origin_.y) * invCellSize_)), 0, gridH_ - 1);
    const int32_t y1 = ClampInt(static_cast<int32_t>(std::floor((maxs.y - origin_.y) * invCellSize_)), 0, gridH_ - 1);

    for (int32_t y = y0; y <= y1; ++y) {
        for (int32_t x = x0; x <= x1; ++x) {
            const CellRange &r = cells_[static_cast<size_t>(y * gridW_ + x)];
            for (uint32_t i = 0; i < r.count; ++i) {
                outPolys.push_back(polyIndices_[r.first + i]);
            }
        }
    }
}

int32_t PolySpatialGrid::FindNearestPoly(const std::vector<NavPoly> &polys,
                                         const Vec3 &pos,
                                         float radius,
                                         float minHeight,
                                         float maxHeight,
                                         uint16_t requiredFlags,
                                         uint16_t forbiddenFlags,
                                         Vec3 *outClosestPoint) const {
    if (polys.empty() || cells_.empty()) {
        return kInvalidNode;
    }
    const float r = (radius > 0.0f) ? radius : 256.0f;
    const float rSq = r * r;
    const float minZ = pos.z - ((minHeight > 0.0f) ? minHeight : 96.0f);
    const float maxZ = pos.z + ((maxHeight > 0.0f) ? maxHeight : 96.0f);

    const int32_t x0 = ClampInt(static_cast<int32_t>(std::floor((pos.x - r - origin_.x) * invCellSize_)), 0, gridW_ - 1);
    const int32_t x1 = ClampInt(static_cast<int32_t>(std::floor((pos.x + r - origin_.x) * invCellSize_)), 0, gridW_ - 1);
    const int32_t y0 = ClampInt(static_cast<int32_t>(std::floor((pos.y - r - origin_.y) * invCellSize_)), 0, gridH_ - 1);
    const int32_t y1 = ClampInt(static_cast<int32_t>(std::floor((pos.y + r - origin_.y) * invCellSize_)), 0, gridH_ - 1);

    int32_t bestIdx = kInvalidNode;
    float bestScore = std::numeric_limits<float>::max();
    Vec3 bestPt{};

    for (int32_t y = y0; y <= y1; ++y) {
        for (int32_t x = x0; x <= x1; ++x) {
            const CellRange &cell = cells_[static_cast<size_t>(y * gridW_ + x)];
            for (uint32_t i = 0; i < cell.count; ++i) {
                const int32_t pi = polyIndices_[cell.first + i];
                const NavPoly &poly = polys[static_cast<size_t>(pi)];

                if (requiredFlags && (poly.flags & requiredFlags) != requiredFlags) {
                    continue;
                }
                if (forbiddenFlags && (poly.flags & forbiddenFlags) != 0) {
                    continue;
                }
                if (poly.maxs.z < minZ || poly.mins.z > maxZ) {
                    continue;
                }
                if (pos.x < poly.mins.x - r || pos.x > poly.maxs.x + r ||
                    pos.y < poly.mins.y - r || pos.y > poly.maxs.y + r) {
                    continue;
                }
                const float ax = (pos.x < poly.mins.x) ? (poly.mins.x - pos.x) : ((pos.x > poly.maxs.x) ? (pos.x - poly.maxs.x) : 0.0f);
                const float ay = (pos.y < poly.mins.y) ? (poly.mins.y - pos.y) : ((pos.y > poly.maxs.y) ? (pos.y - poly.maxs.y) : 0.0f);
                const float az = (pos.z < poly.mins.z) ? (poly.mins.z - pos.z) : ((pos.z > poly.maxs.z) ? (pos.z - poly.maxs.z) : 0.0f);
                if (ax * ax + ay * ay + az * az * 3.0f >= bestScore) {
                    continue;
                }

                const Vec3 cp = ClosestPointOnPoly(poly, pos);
                const float d2 = Dist2DSq(pos, cp);
                if (d2 > rSq) {
                    continue;
                }
                const float dz = std::fabs(cp.z - pos.z);
                /* Prefer directly underfoot polygons on the same floor over adjacent floors */
                const float score = d2 + dz * dz * 3.0f;
                if (score < bestScore) {
                    bestScore = score;
                    bestIdx = pi;
                    bestPt = cp;
                }
            }
        }
    }

    if (bestIdx != kInvalidNode && outClosestPoint) {
        *outClosestPoint = bestPt;
    }
    return bestIdx;
}

bool BuildGroundNavMesh(const ExtractedBspGeometry &geom,
                        const bot_world_bridge_t &bridge,
                        NavHull hull,
                        NavGroundMesh &outMesh) {
    outMesh.Clear();
    outMesh.hull = hull;

    if (geom.rcVerts.empty() || geom.rcTris.empty()) {
        return false;
    }

    const NavHullSpec spec = GetHullSpec(hull);
    const int nverts = static_cast<int>(geom.rcVerts.size() / 3u);
    const int ntris = static_cast<int>(geom.rcTris.size() / 3u);

    /* Adapt cell size on huge maps so voxelization stays bounded & sub-second */
    const float spanX = geom.rcBMax[0] - geom.rcBMin[0];
    const float spanZ = geom.rcBMax[2] - geom.rcBMin[2];
    const float maxHoriz = std::max(spanX, spanZ);
    float cs = 8.0f;
    if (maxHoriz > 6400.0f) {
        cs = std::ceil(maxHoriz / 800.0f);
    }
    const float ch = 3.0f; /* 18u step = exactly 6 voxels */

    rcConfig cfg{};
    cfg.cs = cs;
    cfg.ch = ch;
    cfg.walkableSlopeAngle = spec.maxSlopeDeg;
    cfg.walkableHeight = static_cast<int>(std::ceil(spec.standHeight / ch));
    const int crouchVoxels = static_cast<int>(std::ceil(spec.crouchHeight / ch));
    cfg.walkableClimb = static_cast<int>(std::floor(spec.stepHeight / ch));
    cfg.walkableRadius = std::max(1, static_cast<int>(std::floor(spec.radius / cs)));
    cfg.maxEdgeLen = static_cast<int>(192.0f / cs);
    cfg.maxSimplificationError = 1.4f;
    cfg.minRegionArea = 8;
    cfg.mergeRegionArea = 24;
    cfg.maxVertsPerPoly = static_cast<int>(NavPoly::kMaxVerts);
    cfg.detailSampleDist = cs * 6.0f;
    cfg.detailSampleMaxError = ch * 2.0f;

    rcVcopy(cfg.bmin, geom.rcBMin);
    rcVcopy(cfg.bmax, geom.rcBMax);
    rcCalcGridSize(cfg.bmin, cfg.bmax, cfg.cs, &cfg.width, &cfg.height);

    if (cfg.width <= 0 || cfg.height <= 0 || cfg.width > 2048 || cfg.height > 2048) {
        return false;
    }

    rcContext ctx(false);

    std::unique_ptr<rcHeightfield, RcHeightfieldDeleter> solid(rcAllocHeightfield());
    if (!solid || !rcCreateHeightfield(&ctx, *solid, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch)) {
        return false;
    }

    std::vector<uint8_t> triAreas(static_cast<size_t>(ntris), 0);
    rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle,
                            geom.rcVerts.data(), nverts,
                            geom.rcTris.data(), ntris,
                            triAreas.data());

    if (!rcRasterizeTriangles(&ctx, geom.rcVerts.data(), nverts,
                              geom.rcTris.data(), triAreas.data(), ntris,
                              *solid, cfg.walkableClimb)) {
        return false;
    }

    rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *solid);
    rcFilterLedgeSpans(&ctx, spec.allowCrouch ? crouchVoxels : cfg.walkableHeight, cfg.walkableClimb, *solid);
    rcFilterWalkableLowHeightSpans(&ctx, spec.allowCrouch ? crouchVoxels : cfg.walkableHeight, *solid);

    std::unique_ptr<rcCompactHeightfield, RcCompactDeleter> chf(rcAllocCompactHeightfield());
    if (!chf || !rcBuildCompactHeightfield(&ctx, spec.allowCrouch ? crouchVoxels : cfg.walkableHeight,
                                           cfg.walkableClimb, *solid, *chf)) {
        return false;
    }
    solid.reset();

    if (!rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf)) {
        return false;
    }

    /* Tag crouch-only spans (clearance >= crouchVoxels but < standHeight) */
    if (spec.allowCrouch) {
        for (int i = 0; i < chf->spanCount; ++i) {
            if (chf->areas[i] == RC_NULL_AREA) {
                continue;
            }
            const rcCompactSpan &sp = chf->spans[i];
            if (static_cast<int>(sp.h) < cfg.walkableHeight) {
                chf->areas[i] = kRcAreaCrouch;
            }
        }
    }

    /* Tag water, slime, and lava floor regions from extracted BSP brushes */
    MarkQ2VolumeArea(ctx, *chf, geom.waterVolumes, kRcAreaWater);
    MarkQ2VolumeArea(ctx, *chf, geom.slimeVolumes, kRcAreaSlime);
    MarkQ2VolumeArea(ctx, *chf, geom.lavaVolumes,  kRcAreaLava);

    if (!rcBuildDistanceField(&ctx, *chf)) {
        return false;
    }
    if (!rcBuildRegions(&ctx, *chf, 0, cfg.minRegionArea, cfg.mergeRegionArea)) {
        return false;
    }

    std::unique_ptr<rcContourSet, RcContourDeleter> cset(rcAllocContourSet());
    if (!cset || !rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset)) {
        return false;
    }

    std::unique_ptr<rcPolyMesh, RcPolyMeshDeleter> pmesh(rcAllocPolyMesh());
    if (!pmesh || !rcBuildPolyMesh(&ctx, *cset, cfg.maxVertsPerPoly, *pmesh)) {
        return false;
    }

    if (pmesh->npolys <= 0) {
        return false;
    }

    /* Convert rcPolyMesh into cache-hot Q2-space NavPoly & NavPolyNeighbor arrays */
    const int nvp = pmesh->nvp;
    outMesh.polys.resize(static_cast<size_t>(pmesh->npolys));
    outMesh.neighbors.reserve(static_cast<size_t>(pmesh->npolys) * 4u);

    auto getVertQ2 = [&](uint16_t vIdx) -> Vec3 {
        const uint16_t *v = &pmesh->verts[static_cast<size_t>(vIdx) * 3u];
        const float rc[3] = {
            pmesh->bmin[0] + static_cast<float>(v[0]) * pmesh->cs,
            pmesh->bmin[1] + static_cast<float>(v[1]) * pmesh->ch,
            pmesh->bmin[2] + static_cast<float>(v[2]) * pmesh->cs
        };
        return RecastToQ2(rc);
    };

    for (int pi = 0; pi < pmesh->npolys; ++pi) {
        const uint16_t *p = &pmesh->polys[static_cast<size_t>(pi) * static_cast<size_t>(nvp) * 2u];
        NavPoly &dst = outMesh.polys[static_cast<size_t>(pi)];
        dst.flags = AreaIdToPolyFlags(pmesh->areas[pi]);
        dst.mins = {1e30f, 1e30f, 1e30f};
        dst.maxs = {-1e30f, -1e30f, -1e30f};
        Vec3 sum{};

        uint8_t vc = 0;
        for (int j = 0; j < nvp && j < static_cast<int>(NavPoly::kMaxVerts); ++j) {
            if (p[j] == RC_MESH_NULL_IDX) {
                break;
            }
            const Vec3 vq = getVertQ2(p[j]);
            dst.verts[vc++] = vq;
            sum += vq;
            dst.mins.x = std::min(dst.mins.x, vq.x);
            dst.mins.y = std::min(dst.mins.y, vq.y);
            dst.mins.z = std::min(dst.mins.z, vq.z);
            dst.maxs.x = std::max(dst.maxs.x, vq.x);
            dst.maxs.y = std::max(dst.maxs.y, vq.y);
            dst.maxs.z = std::max(dst.maxs.z, vq.z);
        }
        dst.vertCount = vc;
        if (vc > 0) {
            dst.center = sum / static_cast<float>(vc);
        }
    }

    /* Populate neighbor adjacency & rim/overhang clearance penalties */
    for (int pi = 0; pi < pmesh->npolys; ++pi) {
        const uint16_t *p = &pmesh->polys[static_cast<size_t>(pi) * static_cast<size_t>(nvp) * 2u];
        NavPoly &poly = outMesh.polys[static_cast<size_t>(pi)];
        poly.firstNeighbor = static_cast<uint32_t>(outMesh.neighbors.size());

        int rimCount = 0;
        for (uint8_t ei = 0; ei < poly.vertCount; ++ei) {
            const uint16_t nei = p[nvp + ei];
            const Vec3 &va = poly.verts[ei];
            const Vec3 &vb = poly.verts[(ei + 1) % poly.vertCount];

            if (nei != RC_MESH_NULL_IDX && nei < static_cast<uint16_t>(pmesh->npolys)) {
                NavPolyNeighbor edge{};
                edge.targetPoly = static_cast<int32_t>(nei);
                edge.edgeLeft = va;
                edge.edgeRight = vb;
                edge.portalMid = (va + vb) * 0.5f;
                edge.cost = std::max(4.0f, Dist(poly.center, outMesh.polys[nei].center));
                outMesh.neighbors.push_back(edge);
            } else {
                /* Open boundary edge: probe whether it overhangs a pit/void/hazard */
                if (ProbeRimEdge(bridge, va, vb, poly.center)) {
                    poly.rimEdgeMask |= static_cast<uint8_t>(1u << ei);
                    ++rimCount;
                }
            }
        }

        poly.neighborCount = static_cast<uint16_t>(outMesh.neighbors.size() - poly.firstNeighbor);
        if (rimCount > 0) {
            poly.flags |= kPolyFlagRim;
            /* Continuous penalty scaling with rim exposure; encourages inland routing */
            poly.rimPenalty = 0.25f + 0.15f * static_cast<float>(rimCount);
            /* Bias center slightly inland away from rim edges when wide enough */
            Vec3 push{};
            for (uint8_t ei = 0; ei < poly.vertCount; ++ei) {
                if (!(poly.rimEdgeMask & (1u << ei))) {
                    continue;
                }
                const Vec3 mid = (poly.verts[ei] + poly.verts[(ei + 1) % poly.vertCount]) * 0.5f;
                const Vec3 inward = (poly.center - mid).Normalized2D();
                push += inward;
            }
            if (push.Length2DSq() > 1e-4f) {
                const Vec3 shifted = poly.center + push.Normalized2D() * 12.0f;
                if (PointInPoly2D(poly, shifted.x, shifted.y)) {
                    poly.center.x = shifted.x;
                    poly.center.y = shifted.y;
                }
            }
        }
    }

    /* Update neighbor edge costs to incorporate rim penalties smoothly */
    for (size_t pi = 0; pi < outMesh.polys.size(); ++pi) {
        const NavPoly &src = outMesh.polys[pi];
        for (uint16_t ni = 0; ni < src.neighborCount; ++ni) {
            NavPolyNeighbor &edge = outMesh.neighbors[src.firstNeighbor + ni];
            const NavPoly &dst = outMesh.polys[static_cast<size_t>(edge.targetPoly)];
            float mult = 1.0f + 0.5f * (src.rimPenalty + dst.rimPenalty);
            if (dst.flags & kPolyFlagLava)  mult *= 12.0f;
            if (dst.flags & kPolyFlagSlime) mult *= 6.0f;
            if (dst.flags & kPolyFlagCrouch) mult *= 1.6f;
            edge.cost = std::max(4.0f, Dist(src.center, dst.center) * mult);
        }
    }

    outMesh.spatialGrid.Build(outMesh.polys, 128.0f);
    return !outMesh.polys.empty();
}

} // namespace fntech2::bot
