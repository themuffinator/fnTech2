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

#include "nav_graph.hpp"
#include "bot_physics.hpp"

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace fntech2::bot {

namespace {

bool StartsWithNoCase(const std::string &s, const char *prefix) {
    size_t i = 0;
    for (; prefix[i]; ++i) {
        if (i >= s.size()) return false;
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

bool EqualsNoCaseStr(const std::string &a, const std::string &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

void CopyName(char dst[48], const std::string &src) {
    const size_t n = std::min<size_t>(47, src.size());
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

/* Binary serialization helpers */
struct BinWriter {
    std::vector<uint8_t> buf;

    template <typename T>
    void Write(const T &v) {
        const auto *p = reinterpret_cast<const uint8_t *>(&v);
        buf.insert(buf.end(), p, p + sizeof(T));
    }

    template <typename T>
    void WriteVec(const std::vector<T> &vec) {
        const uint32_t n = static_cast<uint32_t>(vec.size());
        Write(n);
        if (n > 0) {
            const auto *p = reinterpret_cast<const uint8_t *>(vec.data());
            buf.insert(buf.end(), p, p + static_cast<size_t>(n) * sizeof(T));
        }
    }
};

struct BinReader {
    const uint8_t *ptr = nullptr;
    size_t remaining = 0;

    template <typename T>
    bool Read(T &out) {
        if (remaining < sizeof(T)) return false;
        std::memcpy(&out, ptr, sizeof(T));
        ptr += sizeof(T);
        remaining -= sizeof(T);
        return true;
    }

    template <typename T>
    bool ReadVec(std::vector<T> &out, uint32_t maxCount) {
        uint32_t n = 0;
        if (!Read(n) || n > maxCount) return false;
        const size_t bytes = static_cast<size_t>(n) * sizeof(T);
        if (remaining < bytes) return false;
        out.resize(n);
        if (bytes > 0) {
            std::memcpy(out.data(), ptr, bytes);
            ptr += bytes;
            remaining -= bytes;
        }
        return true;
    }
};

} // namespace

void NavGraph::Clear() {
    geometryHash_ = 0;
    ground_.Clear();
    volume_.Clear();
    portals_.clear();
    nodePortalIndices_.clear();
    wccId_.clear();
    sccId_.clear();
    wccCount_ = 0;
    sccCount_ = 0;
    sccWordsPerRow_ = 0;
    sccReachBits_.clear();
}

bool NavGraph::Build(const ExtractedBspGeometry &geom,
                     const bot_world_bridge_t &bridge,
                     NavHull hull) {
    Clear();
    hull_ = hull;
    geometryHash_ = geom.geometryHash;

    if (!BuildGroundNavMesh(geom, bridge, hull, ground_)) {
        return false;
    }

    const int32_t groundCount = GroundNodeCount();
    volume_.Build(geom, bridge, ground_, groundCount, portals_);

    SynthesizeEntityPortals(geom, bridge);
    SynthesizeLadderPortals(geom);
    if (hull == NavHull::Player) {
        SynthesizeBallisticPortals(bridge);
    }

    IndexPortalsOnNodes();
    ComputeWccAndScc();
    return Ready();
}

void NavGraph::SynthesizeEntityPortals(const ExtractedBspGeometry &geom,
                                       const bot_world_bridge_t &bridge) {
    auto getSubmodelBox = [&](const MapEntityRecord &e, Vec3 &outMin, Vec3 &outMax) -> bool {
        if (e.modelIndex > 0 && static_cast<size_t>(e.modelIndex) < geom.submodels.size()) {
            const bot_bsp_submodel_t &m = geom.submodels[static_cast<size_t>(e.modelIndex)];
            outMin = Vec3{m.mins} + e.origin;
            outMax = Vec3{m.maxs} + e.origin;
            return true;
        }
        return false;
    };

    /* Build destination lookup for teleporters */
    auto findTargetEntity = [&](const std::string &targetName) -> const MapEntityRecord * {
        if (targetName.empty()) return nullptr;
        for (const MapEntityRecord &e : geom.entities) {
            if (!e.targetname.empty() && EqualsNoCaseStr(e.targetname, targetName)) {
                return &e;
            }
        }
        return nullptr;
    };

    /* Check if any func_button targets a given door targetname */
    auto findButtonFor = [&](const std::string &doorTargetName) -> const MapEntityRecord * {
        if (doorTargetName.empty()) return nullptr;
        for (const MapEntityRecord &e : geom.entities) {
            if (StartsWithNoCase(e.classname, "func_button") &&
                !e.target.empty() && EqualsNoCaseStr(e.target, doorTargetName)) {
                return &e;
            }
        }
        return nullptr;
    };

    for (const MapEntityRecord &ent : geom.entities) {
        /* 1. Teleporters (trigger_teleport / misc_teleporter) */
        if (StartsWithNoCase(ent.classname, "trigger_teleport") ||
            StartsWithNoCase(ent.classname, "misc_teleporter")) {
            if (StartsWithNoCase(ent.classname, "misc_teleporter_dest")) {
                continue;
            }
            const MapEntityRecord *dest = findTargetEntity(ent.target);
            if (!dest || !dest->hasOrigin) {
                continue;
            }
            Vec3 srcCenter = ent.origin;
            Vec3 mins{}, maxs{};
            if (getSubmodelBox(ent, mins, maxs)) {
                srcCenter = (mins + maxs) * 0.5f;
                srcCenter.z = mins.z + 4.0f;
            }
            Vec3 srcPt{}, dstPt{};
            const int32_t fromPoly = ground_.spatialGrid.FindNearestPoly(
                ground_.polys, srcCenter, 160.0f, 96.0f, 96.0f, 0, kPolyFlagLava | kPolyFlagSlime, &srcPt);
            const int32_t toPoly = ground_.spatialGrid.FindNearestPoly(
                ground_.polys, dest->origin, 160.0f, 128.0f, 64.0f, 0, kPolyFlagLava | kPolyFlagSlime, &dstPt);

            if (fromPoly != kInvalidNode && toPoly != kInvalidNode && fromPoly != toPoly) {
                NavPortal p{};
                p.fromNode = fromPoly;
                p.toNode = toPoly;
                p.type = PortalType::Teleport;
                p.flags = kPortalFlagOneWay;
                p.start = srcCenter;
                p.apex = srcCenter;
                p.end = dstPt;
                p.cost = 16.0f; /* near-instant traversal */
                p.modelIndex = ent.modelIndex;
                p.entityMins = mins;
                p.entityMaxs = maxs;
                CopyName(p.targetName, ent.targetname);
                portals_.push_back(p);
            }
            continue;
        }

        /* 2. Elevators / Platforms (func_plat) */
        if (StartsWithNoCase(ent.classname, "func_plat")) {
            Vec3 mins{}, maxs{};
            if (!getSubmodelBox(ent, mins, maxs)) {
                continue;
            }
            const float lip = (ent.lip != 0.0f) ? ent.lip : 8.0f;
            const float travel = (ent.height > 0.0f) ? ent.height : std::max(32.0f, (maxs.z - mins.z) - lip);
            const Vec3 deckXY{(mins.x + maxs.x) * 0.5f, (mins.y + maxs.y) * 0.5f, 0.0f};
            const Vec3 topDeck{deckXY.x, deckXY.y, maxs.z};
            const Vec3 botDeck{deckXY.x, deckXY.y, maxs.z - travel};

            /* Find boarding poly near bottom deck & exit poly near top deck */
            Vec3 botPt{}, topPt{};
            const float searchR = std::max(maxs.x - mins.x, maxs.y - mins.y) * 0.75f + 96.0f;
            const int32_t botPoly = ground_.spatialGrid.FindNearestPoly(
                ground_.polys, botDeck, searchR, 64.0f, 64.0f, 0, kPolyFlagLava | kPolyFlagSlime, &botPt);
            const int32_t topPoly = ground_.spatialGrid.FindNearestPoly(
                ground_.polys, topDeck, searchR, 64.0f, 64.0f, 0, kPolyFlagLava | kPolyFlagSlime, &topPt);

            if (botPoly != kInvalidNode && topPoly != kInvalidNode && botPoly != topPoly) {
                const float speed = (ent.speed > 10.0f) ? ent.speed : 200.0f;
                const float rideCost = (travel / speed) * kMaxRunSpeed + 48.0f;

                NavPortal upP{};
                upP.fromNode = botPoly;
                upP.toNode = topPoly;
                upP.type = PortalType::Plat;
                upP.flags = kPortalFlagNone;
                upP.start = botDeck;
                upP.apex = (botDeck + topDeck) * 0.5f;
                upP.end = topPt;
                upP.cost = rideCost;
                upP.jumpHeight = travel;
                upP.modelIndex = ent.modelIndex;
                upP.entityMins = mins;
                upP.entityMaxs = maxs;
                CopyName(upP.targetName, ent.targetname);
                portals_.push_back(upP);
            }
            continue;
        }

        /* 3. Doors (func_door / func_door_rotating): tag passive vs button/keyed */
        if (StartsWithNoCase(ent.classname, "func_door")) {
            Vec3 mins{}, maxs{};
            if (!getSubmodelBox(ent, mins, maxs)) {
                continue;
            }
            const Vec3 center = (mins + maxs) * 0.5f;
            const Vec3 size = maxs - mins;
            /* Determine thin axis across doorway */
            Vec3 acrossDir = (size.x < size.y) ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f};
            const float halfSpan = std::min(size.x, size.y) * 0.5f + 36.0f;
            const Vec3 sideA{center.x - acrossDir.x * halfSpan, center.y - acrossDir.y * halfSpan, mins.z + 4.0f};
            const Vec3 sideB{center.x + acrossDir.x * halfSpan, center.y + acrossDir.y * halfSpan, mins.z + 4.0f};

            Vec3 ptA{}, ptB{};
            const int32_t polyA = ground_.spatialGrid.FindNearestPoly(
                ground_.polys, sideA, 96.0f, 64.0f, 64.0f, 0, kPolyFlagLava | kPolyFlagSlime, &ptA);
            const int32_t polyB = ground_.spatialGrid.FindNearestPoly(
                ground_.polys, sideB, 96.0f, 64.0f, 64.0f, 0, kPolyFlagLava | kPolyFlagSlime, &ptB);

            uint16_t dflags = kPortalFlagBidirectional;
            if (!ent.targetname.empty()) {
                if (findButtonFor(ent.targetname) != nullptr) {
                    dflags |= kPortalFlagButtonDoor;
                } else {
                    dflags |= kPortalFlagKeyedDoor;
                }
            }
            if (ent.dmg > 0.0f && (ent.spawnflags & 1u)) {
                dflags |= kPortalFlagShootDoor;
            }

            if (polyA != kInvalidNode && polyB != kInvalidNode && polyA != polyB) {
                ground_.polys[static_cast<size_t>(polyA)].flags |= kPolyFlagDoorway;
                ground_.polys[static_cast<size_t>(polyB)].flags |= kPolyFlagDoorway;

                const float doorCost = Dist(ptA, ptB) + ((dflags & kPortalFlagKeyedDoor) ? 120.0f : 32.0f);

                NavPortal pAB{};
                pAB.fromNode = polyA;
                pAB.toNode = polyB;
                pAB.type = PortalType::Door;
                pAB.flags = dflags;
                pAB.start = ptA;
                pAB.apex = Vec3{center.x, center.y, mins.z + 4.0f};
                pAB.end = ptB;
                pAB.cost = doorCost;
                pAB.modelIndex = ent.modelIndex;
                pAB.entityMins = mins;
                pAB.entityMaxs = maxs;
                CopyName(pAB.targetName, ent.targetname);
                portals_.push_back(pAB);

                NavPortal pBA = pAB;
                pBA.fromNode = polyB;
                pBA.toNode = polyA;
                pBA.start = ptB;
                pBA.end = ptA;
                portals_.push_back(pBA);
            }
            continue;
        }

        /* 4. Jump pads / pushers (trigger_push) */
        if (StartsWithNoCase(ent.classname, "trigger_push")) {
            Vec3 mins{}, maxs{};
            if (!getSubmodelBox(ent, mins, maxs)) {
                continue;
            }
            const Vec3 padCenter{(mins.x + maxs.x) * 0.5f, (mins.y + maxs.y) * 0.5f, mins.z + 4.0f};
            Vec3 pushDir{};
            if (ent.angle == -1.0f) {
                pushDir = {0.0f, 0.0f, 1.0f};
            } else if (ent.angle == -2.0f) {
                pushDir = {0.0f, 0.0f, -1.0f};
            } else {
                AngleVectors(ent.angles, &pushDir, nullptr, nullptr);
            }
            const float speed = (ent.speed > 1.0f) ? ent.speed : 1000.0f;
            /* Q2 trigger_push scales speed by 10x for velocity (clamp default 1000 pushers safely) */
            const Vec3 launchVel = pushDir * std::clamp(speed * 10.0f, 100.0f, 3000.0f);

            Vec3 landing{};
            float impactVz = 0.0f;
            uint32_t landC = 0u;
            if (!SampleLandingFloor(bridge, padCenter + Vec3{0.0f, 0.0f, 28.0f}, launchVel,
                                    kDefaultGravity, -1, &landing, &impactVz, &landC)) {
                continue;
            }
            if (landC & BOT_MASK_HAZARD) {
                continue;
            }

            Vec3 srcPt{}, dstPt{};
            const int32_t fromPoly = ground_.spatialGrid.FindNearestPoly(
                ground_.polys, padCenter, 128.0f, 64.0f, 64.0f, 0, kPolyFlagLava | kPolyFlagSlime, &srcPt);
            const int32_t toPoly = ground_.spatialGrid.FindNearestPoly(
                ground_.polys, landing, 128.0f, 64.0f, 64.0f, 0, kPolyFlagLava | kPolyFlagSlime, &dstPt);

            if (fromPoly != kInvalidNode && toPoly != kInvalidNode && fromPoly != toPoly) {
                NavPortal p{};
                p.fromNode = fromPoly;
                p.toNode = toPoly;
                p.type = PortalType::Pusher;
                p.flags = kPortalFlagOneWay;
                p.start = padCenter;
                p.apex = (padCenter + dstPt) * 0.5f + Vec3{0.0f, 0.0f, 96.0f};
                p.end = dstPt;
                p.normal = pushDir;
                p.cost = std::max(32.0f, Dist(padCenter, dstPt) * 0.7f);
                p.modelIndex = ent.modelIndex;
                p.entityMins = mins;
                p.entityMaxs = maxs;
                portals_.push_back(p);
            }
        }
    }
}

void NavGraph::SynthesizeLadderPortals(const ExtractedBspGeometry &geom) {
    for (const ExtractedBrushVolume &lad : geom.ladderVolumes) {
        const float height = lad.maxs.z - lad.mins.z;
        if (height < 24.0f) {
            continue;
        }
        const Vec3 midXY{(lad.mins.x + lad.maxs.x) * 0.5f, (lad.mins.y + lad.maxs.y) * 0.5f, 0.0f};
        Vec3 climbNormal = lad.primaryNormal.Normalized2D();
        if (climbNormal.Length2DSq() < 0.25f) {
            climbNormal = {1.0f, 0.0f, 0.0f};
        }

        const Vec3 botProbe{midXY.x + climbNormal.x * 24.0f, midXY.y + climbNormal.y * 24.0f, lad.mins.z + 4.0f};
        const Vec3 topProbe{midXY.x - climbNormal.x * 24.0f, midXY.y - climbNormal.y * 24.0f, lad.maxs.z + 4.0f};

        Vec3 botPt{}, topPt{};
        const int32_t botPoly = ground_.spatialGrid.FindNearestPoly(
            ground_.polys, botProbe, 96.0f, 64.0f, 64.0f, 0, kPolyFlagLava | kPolyFlagSlime, &botPt);
        int32_t topPoly = ground_.spatialGrid.FindNearestPoly(
            ground_.polys, topProbe, 96.0f, 48.0f, 48.0f, 0, kPolyFlagLava | kPolyFlagSlime, &topPt);
        if (topPoly == kInvalidNode) {
            /* Try opposite side of ladder top */
            const Vec3 altTop{midXY.x + climbNormal.x * 24.0f, midXY.y + climbNormal.y * 24.0f, lad.maxs.z + 4.0f};
            topPoly = ground_.spatialGrid.FindNearestPoly(
                ground_.polys, altTop, 96.0f, 48.0f, 48.0f, 0, kPolyFlagLava | kPolyFlagSlime, &topPt);
        }

        if (botPoly != kInvalidNode && topPoly != kInvalidNode && botPoly != topPoly) {
            const float climbCost = height * 1.6f + 32.0f;

            NavPortal upP{};
            upP.fromNode = botPoly;
            upP.toNode = topPoly;
            upP.type = PortalType::Ladder;
            upP.flags = kPortalFlagBidirectional;
            upP.start = botPt;
            upP.apex = Vec3{midXY.x + climbNormal.x * 16.0f, midXY.y + climbNormal.y * 16.0f, (lad.mins.z + lad.maxs.z) * 0.5f};
            upP.end = topPt;
            upP.normal = climbNormal;
            upP.cost = climbCost;
            upP.jumpHeight = height;
            upP.entityMins = lad.mins;
            upP.entityMaxs = lad.maxs;
            portals_.push_back(upP);

            NavPortal dnP = upP;
            dnP.fromNode = topPoly;
            dnP.toNode = botPoly;
            dnP.start = topPt;
            dnP.end = botPt;
            dnP.jumpHeight = 0.0f;
            dnP.dropHeight = height;
            portals_.push_back(dnP);
        }
    }
}

void NavGraph::SynthesizeBallisticPortals(const bot_world_bridge_t &bridge) {
    if (!bridge.trace || ground_.polys.empty()) {
        return;
    }

    constexpr size_t kMaxBallisticPortals = 2048;
    size_t added = 0;

    std::vector<int32_t> candidates;
    candidates.reserve(64);

    for (int32_t pi = 0; pi < static_cast<int32_t>(ground_.polys.size()) && added < kMaxBallisticPortals; ++pi) {
        const NavPoly &src = ground_.polys[static_cast<size_t>(pi)];
        if (src.flags & (kPolyFlagLava | kPolyFlagSlime)) {
            continue;
        }
        /* Only test from polygons that have at least one open boundary/rim edge */
        bool hasOpenEdge = (src.rimEdgeMask != 0);
        if (!hasOpenEdge && src.neighborCount < src.vertCount) {
            hasOpenEdge = true;
        }
        if (!hasOpenEdge) {
            continue;
        }

        const Vec3 qMin = src.mins - Vec3{240.0f, 240.0f, 384.0f};
        const Vec3 qMax = src.maxs + Vec3{240.0f, 240.0f, 80.0f};
        ground_.spatialGrid.QueryBox2D(qMin, qMax, candidates);
        std::sort(candidates.begin(), candidates.end());
        candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());

        int linksFromPoly = 0;
        for (int32_t ti : candidates) {
            if (ti == pi || linksFromPoly >= 3 || added >= kMaxBallisticPortals) {
                continue;
            }
            /* Skip already-adjacent walking neighbors */
            bool alreadyNeighbor = false;
            for (uint16_t ni = 0; ni < src.neighborCount; ++ni) {
                if (ground_.neighbors[src.firstNeighbor + ni].targetPoly == ti) {
                    alreadyNeighbor = true;
                    break;
                }
            }
            if (alreadyNeighbor) {
                continue;
            }

            const NavPoly &dst = ground_.polys[static_cast<size_t>(ti)];
            if (dst.flags & (kPolyFlagLava | kPolyFlagSlime)) {
                continue;
            }

            const Vec3 fromPt = ClosestPointOnPoly(src, dst.center);
            const Vec3 toPt = ClosestPointOnPoly(dst, fromPt);
            const float dz = toPt.z - fromPt.z;
            const float d2D = Dist2D(fromPt, toPt);
            if (d2D < 20.0f || d2D > 240.0f) {
                continue;
            }

            TrajectoryProof proof{};
            if (dz < -kStepSize - 4.0f && dz >= -320.0f && d2D <= 180.0f) {
                proof = ProveDropLink(bridge, fromPt, toPt, 320.0f, kDefaultGravity);
            } else if (dz >= -128.0f && dz <= 52.0f && d2D <= 220.0f) {
                proof = ProveJumpLink(bridge, fromPt, toPt, kMaxRunSpeed, kDefaultGravity);
            }

            if (!proof.feasible || proof.predictedFallDamage > 25) {
                continue;
            }

            NavPortal p{};
            p.fromNode = pi;
            p.toNode = ti;
            p.flags = kPortalFlagOneWay;
            if (proof.requiresStrafeJump) {
                p.flags |= kPortalFlagStrafeJump;
            }
            switch (proof.kind) {
            case TrajectoryKind::WalkOffLedge: p.type = PortalType::WalkOffLedge; break;
            case TrajectoryKind::BarrierJump:  p.type = PortalType::BarrierJump;  break;
            case TrajectoryKind::LongJump:
            default:                           p.type = PortalType::LongJump;     break;
            }
            p.start = proof.takeoff;
            p.apex = proof.apex;
            p.end = proof.landing;
            p.dropHeight = proof.dropHeight;
            p.jumpHeight = proof.jumpHeight;
            p.cost = std::max(32.0f, Dist(proof.takeoff, proof.landing) * 1.35f +
                                     static_cast<float>(proof.predictedFallDamage) * 6.0f);
            portals_.push_back(p);
            ++linksFromPoly;
            ++added;
        }
    }
}

void NavGraph::IndexPortalsOnNodes() {
    const int32_t groundCount = GroundNodeCount();
    const int32_t totalNodes = TotalNodeCount();

    for (NavPoly &p : ground_.polys) {
        p.firstPortal = 0;
        p.portalCount = 0;
    }
    for (NavVolumeCell &c : volume_.Cells()) {
        c.firstPortal = 0;
        c.portalCount = 0;
    }

    if (totalNodes <= 0 || portals_.empty()) {
        nodePortalIndices_.clear();
        return;
    }

    std::vector<uint32_t> counts(static_cast<size_t>(totalNodes), 0u);
    for (const NavPortal &p : portals_) {
        if (p.fromNode >= 0 && p.fromNode < totalNodes && p.toNode >= 0 && p.toNode < totalNodes) {
            ++counts[static_cast<size_t>(p.fromNode)];
        }
    }

    std::vector<uint32_t> offsets(static_cast<size_t>(totalNodes), 0u);
    uint32_t cursor = 0;
    for (int32_t i = 0; i < totalNodes; ++i) {
        offsets[static_cast<size_t>(i)] = cursor;
        if (i < groundCount) {
            ground_.polys[static_cast<size_t>(i)].firstPortal = cursor;
            ground_.polys[static_cast<size_t>(i)].portalCount = static_cast<uint16_t>(counts[static_cast<size_t>(i)]);
        } else {
            NavVolumeCell &c = volume_.Cells()[static_cast<size_t>(i - groundCount)];
            c.firstPortal = cursor;
            c.portalCount = static_cast<uint16_t>(counts[static_cast<size_t>(i)]);
        }
        cursor += counts[static_cast<size_t>(i)];
    }

    nodePortalIndices_.assign(cursor, 0u);
    for (uint32_t pi = 0; pi < static_cast<uint32_t>(portals_.size()); ++pi) {
        const NavPortal &p = portals_[pi];
        if (p.fromNode >= 0 && p.fromNode < totalNodes && p.toNode >= 0 && p.toNode < totalNodes) {
            nodePortalIndices_[offsets[static_cast<size_t>(p.fromNode)]++] = pi;
        }
    }
}

void NavGraph::ComputeWccAndScc() {
    const int32_t N = TotalNodeCount();
    const int32_t groundCount = GroundNodeCount();
    wccId_.assign(static_cast<size_t>(N), 0u);
    sccId_.assign(static_cast<size_t>(N), 0u);
    wccCount_ = 0;
    sccCount_ = 0;
    sccWordsPerRow_ = 0;
    sccReachBits_.clear();

    if (N <= 0) {
        return;
    }

    auto forEachOutEdge = [&](int32_t u, auto &&fn) {
        if (u < groundCount) {
            const NavPoly &poly = ground_.polys[static_cast<size_t>(u)];
            for (uint16_t i = 0; i < poly.neighborCount; ++i) {
                fn(ground_.neighbors[poly.firstNeighbor + i].targetPoly);
            }
            for (uint16_t i = 0; i < poly.portalCount; ++i) {
                fn(portals_[nodePortalIndices_[poly.firstPortal + i]].toNode);
            }
        } else {
            const NavVolumeCell &cell = volume_.Cells()[static_cast<size_t>(u - groundCount)];
            for (uint16_t i = 0; i < cell.neighborCount; ++i) {
                fn(volume_.Edges()[cell.firstNeighbor + i].targetNode);
            }
            for (uint16_t i = 0; i < cell.portalCount; ++i) {
                fn(portals_[nodePortalIndices_[cell.firstPortal + i]].toNode);
            }
        }
    };

    /* 1. Union-Find for Weakly Connected Components (WCC) */
    std::vector<int32_t> parent(static_cast<size_t>(N));
    for (int32_t i = 0; i < N; ++i) parent[static_cast<size_t>(i)] = i;

    auto findRoot = [&](int32_t x) {
        while (parent[static_cast<size_t>(x)] != x) {
            parent[static_cast<size_t>(x)] = parent[static_cast<size_t>(parent[static_cast<size_t>(x)])];
            x = parent[static_cast<size_t>(x)];
        }
        return x;
    };
    auto unite = [&](int32_t a, int32_t b) {
        int32_t ra = findRoot(a);
        int32_t rb = findRoot(b);
        if (ra != rb) parent[static_cast<size_t>(rb)] = ra;
    };

    for (int32_t u = 0; u < N; ++u) {
        forEachOutEdge(u, [&](int32_t v) {
            if (v >= 0 && v < N) unite(u, v);
        });
    }

    std::vector<int32_t> rootToWcc(static_cast<size_t>(N), -1);
    for (int32_t i = 0; i < N; ++i) {
        const int32_t r = findRoot(i);
        if (rootToWcc[static_cast<size_t>(r)] < 0) {
            rootToWcc[static_cast<size_t>(r)] = static_cast<int32_t>(wccCount_++);
        }
        wccId_[static_cast<size_t>(i)] = static_cast<uint32_t>(rootToWcc[static_cast<size_t>(r)]);
    }

    /* 2. Iterative Tarjan's Strongly Connected Components (SCC)
     *    Assigns SCC IDs in reverse topological order: every directed edge A -> B
     *    between distinct SCCs has sccId[A] > sccId[B]. */
    std::vector<int32_t> disc(static_cast<size_t>(N), -1);
    std::vector<int32_t> low(static_cast<size_t>(N), 0);
    std::vector<uint8_t> onStack(static_cast<size_t>(N), 0);
    std::vector<int32_t> tarjanStack;
    tarjanStack.reserve(static_cast<size_t>(N));

    struct DfsFrame {
        int32_t node;
        uint32_t edgeIdx;
    };
    std::vector<DfsFrame> callStack;
    callStack.reserve(256);

    /* Collect contiguous adjacency list for clean O(1) indexed iteration */
    std::vector<uint32_t> adjFirst(static_cast<size_t>(N) + 1u, 0u);
    for (int32_t u = 0; u < N; ++u) {
        uint32_t deg = 0;
        forEachOutEdge(u, [&](int32_t v) {
            if (v >= 0 && v < N) ++deg;
        });
        adjFirst[static_cast<size_t>(u) + 1u] = adjFirst[static_cast<size_t>(u)] + deg;
    }
    std::vector<int32_t> adjEdges(adjFirst[static_cast<size_t>(N)]);
    for (int32_t u = 0; u < N; ++u) {
        uint32_t pos = adjFirst[static_cast<size_t>(u)];
        forEachOutEdge(u, [&](int32_t v) {
            if (v >= 0 && v < N) adjEdges[pos++] = v;
        });
    }

    int32_t timer = 0;
    for (int32_t start = 0; start < N; ++start) {
        if (disc[static_cast<size_t>(start)] != -1) {
            continue;
        }
        disc[static_cast<size_t>(start)] = low[static_cast<size_t>(start)] = timer++;
        tarjanStack.push_back(start);
        onStack[static_cast<size_t>(start)] = 1;
        callStack.push_back({start, adjFirst[static_cast<size_t>(start)]});

        while (!callStack.empty()) {
            DfsFrame &fr = callStack.back();
            const int32_t u = fr.node;
            const uint32_t endEdge = adjFirst[static_cast<size_t>(u) + 1u];

            if (fr.edgeIdx < endEdge) {
                const int32_t v = adjEdges[fr.edgeIdx++];
                if (disc[static_cast<size_t>(v)] == -1) {
                    disc[static_cast<size_t>(v)] = low[static_cast<size_t>(v)] = timer++;
                    tarjanStack.push_back(v);
                    onStack[static_cast<size_t>(v)] = 1;
                    callStack.push_back({v, adjFirst[static_cast<size_t>(v)]});
                } else if (onStack[static_cast<size_t>(v)]) {
                    low[static_cast<size_t>(u)] = std::min(low[static_cast<size_t>(u)], disc[static_cast<size_t>(v)]);
                }
            } else {
                callStack.pop_back();
                if (!callStack.empty()) {
                    const int32_t p = callStack.back().node;
                    low[static_cast<size_t>(p)] = std::min(low[static_cast<size_t>(p)], low[static_cast<size_t>(u)]);
                }
                if (low[static_cast<size_t>(u)] == disc[static_cast<size_t>(u)]) {
                    const uint32_t cid = sccCount_++;
                    while (true) {
                        const int32_t w = tarjanStack.back();
                        tarjanStack.pop_back();
                        onStack[static_cast<size_t>(w)] = 0;
                        sccId_[static_cast<size_t>(w)] = cid;
                        if (w == u) break;
                    }
                }
            }
        }
    }

    /* 3. Exact condensation-DAG reachability bitset when sccCount_ <= kMaxExactSccBitset */
    if (sccCount_ > 0 && sccCount_ <= kMaxExactSccBitset) {
        sccWordsPerRow_ = (sccCount_ + 63u) / 64u;
        sccReachBits_.assign(static_cast<size_t>(sccCount_) * sccWordsPerRow_, 0ULL);

        for (uint32_t c = 0; c < sccCount_; ++c) {
            sccReachBits_[static_cast<size_t>(c) * sccWordsPerRow_ + (c >> 6)] |= (1ULL << (c & 63u));
        }

        /* Build condensation edges */
        std::vector<std::vector<uint32_t>> dagOut(sccCount_);
        for (int32_t u = 0; u < N; ++u) {
            const uint32_t cu = sccId_[static_cast<size_t>(u)];
            for (uint32_t ei = adjFirst[static_cast<size_t>(u)]; ei < adjFirst[static_cast<size_t>(u) + 1u]; ++ei) {
                const uint32_t cv = sccId_[static_cast<size_t>(adjEdges[ei])];
                if (cu != cv) {
                    dagOut[cu].push_back(cv);
                }
            }
        }

        /* Deduplicate condensation edges before transitive closure sweep. */
        for (uint32_t c = 0; c < sccCount_; ++c) {
            auto &out = dagOut[c];
            if (out.size() > 1u) {
                std::sort(out.begin(), out.end());
                out.erase(std::unique(out.begin(), out.end()), out.end());
            }
            uint64_t *rowC = &sccReachBits_[static_cast<size_t>(c) * sccWordsPerRow_];
            for (uint32_t target : out) {
                const uint64_t *rowT = &sccReachBits_[static_cast<size_t>(target) * sccWordsPerRow_];
                for (uint32_t w = 0; w < sccWordsPerRow_; ++w) {
                    rowC[w] |= rowT[w];
                }
            }
        }
    }
}

bool NavGraph::CanPossiblyReach(int32_t fromNode, int32_t toNode) const {
    const int32_t N = TotalNodeCount();
    if (fromNode < 0 || fromNode >= N || toNode < 0 || toNode >= N) {
        return false;
    }
    if (fromNode == toNode) {
        return true;
    }
    if (wccId_[static_cast<size_t>(fromNode)] != wccId_[static_cast<size_t>(toNode)]) {
        return false;
    }
    const uint32_t sa = sccId_[static_cast<size_t>(fromNode)];
    const uint32_t sb = sccId_[static_cast<size_t>(toNode)];
    if (sa == sb) {
        return true;
    }
    if (sa < sb) {
        /* Tarjan reverse topological order guarantees no directed path exists */
        return false;
    }
    if (sccWordsPerRow_ > 0) {
        const uint64_t word = sccReachBits_[static_cast<size_t>(sa) * sccWordsPerRow_ + (sb >> 6)];
        return (word & (1ULL << (sb & 63u))) != 0ULL;
    }
    return true;
}

Vec3 NavGraph::NodePosition(int32_t node) const {
    const int32_t groundCount = GroundNodeCount();
    if (node >= 0 && node < groundCount) {
        return ground_.polys[static_cast<size_t>(node)].center;
    }
    if (node >= groundCount && node < TotalNodeCount()) {
        return volume_.Cells()[static_cast<size_t>(node - groundCount)].center;
    }
    return {};
}

int32_t NavGraph::FindNearestNode(const Vec3 &pos,
                                  float radius,
                                  float minHeight,
                                  float maxHeight,
                                  uint32_t pathFlags,
                                  bool ignoreNodeFlags,
                                  Vec3 *outPoint) const {
    const bool wantsWalk = ignoreNodeFlags || ((pathFlags & BOT_PFLAG_WALK) != 0);
    const bool wantsWater = ignoreNodeFlags || ((pathFlags & BOT_PFLAG_WATER) != 0);

    if (wantsWater && !wantsWalk) {
        const int32_t ci = volume_.FindNearestCell(pos, radius > 0.0f ? radius : 192.0f, true);
        if (ci != kInvalidNode) {
            if (outPoint) *outPoint = volume_.Cells()[static_cast<size_t>(ci)].center;
            return GroundNodeCount() + ci;
        }
        /* Fall back to underwater ground polys if shallow water */
        const int32_t pi = ground_.spatialGrid.FindNearestPoly(
            ground_.polys, pos, radius, minHeight, maxHeight, kPolyFlagWater, 0, outPoint);
        return pi;
    }

    /* Check ground navmesh first when walking */
    if (wantsWalk) {
        const uint16_t forbidden = ignoreNodeFlags ? 0 : (kPolyFlagLava | kPolyFlagSlime);
        const int32_t pi = ground_.spatialGrid.FindNearestPoly(
            ground_.polys, pos, radius, minHeight, maxHeight, 0, forbidden, outPoint);
        if (pi != kInvalidNode) {
            return pi;
        }
        /* Retry allowing hazard polys if agent is currently standing in slime/lava */
        if (forbidden != 0) {
            const int32_t hazardPi = ground_.spatialGrid.FindNearestPoly(
                ground_.polys, pos, radius, minHeight, maxHeight, 0, 0, outPoint);
            if (hazardPi != kInvalidNode) {
                return hazardPi;
            }
        }
    }

    if (wantsWater) {
        const int32_t ci = volume_.FindNearestCell(pos, radius > 0.0f ? radius : 192.0f, false);
        if (ci != kInvalidNode) {
            if (outPoint) *outPoint = volume_.Cells()[static_cast<size_t>(ci)].center;
            return GroundNodeCount() + ci;
        }
    }

    return kInvalidNode;
}

void NavGraph::BindLiveEntities(const bot_world_bridge_t &bridge) {
    if (!bridge.get_num_edicts || !bridge.read_entity || portals_.empty()) {
        return;
    }

    struct LiveBindEnt {
        int32_t     entnum;
        uint32_t    categories;
        Vec3        mid;
        const char  *targetname;
    };
    const int32_t numEdicts = bridge.get_num_edicts(bridge.user_data);
    std::vector<LiveBindEnt> liveEnts;
    liveEnts.reserve(64);
    for (int32_t e = 1; e < numEdicts; ++e) {
        bot_entity_snapshot_t snap{};
        if (!bridge.read_entity(bridge.user_data, e, &snap) || !snap.inuse) {
            continue;
        }
        if (snap.categories & (BOT_ENTCAT_DOOR | BOT_ENTCAT_PLAT | BOT_ENTCAT_BUTTON)) {
            liveEnts.push_back({e, snap.categories,
                                (Vec3{snap.absmin} + Vec3{snap.absmax}) * 0.5f,
                                snap.targetname});
        }
    }

    for (NavPortal &p : portals_) {
        p.entnum = -1;
        p.triggerEntnum = -1;
        if (p.modelIndex <= 0 && p.targetName[0] == '\0') {
            continue;
        }
        const Vec3 pMid = (p.entityMins + p.entityMaxs) * 0.5f;
        for (const LiveBindEnt &le : liveEnts) {
            if (p.type == PortalType::Door && (le.categories & BOT_ENTCAT_DOOR)) {
                if (Dist(pMid, le.mid) < 96.0f ||
                    (p.targetName[0] && le.targetname && std::strcmp(p.targetName, le.targetname) == 0)) {
                    p.entnum = le.entnum;
                    break;
                }
            } else if (p.type == PortalType::Plat && (le.categories & BOT_ENTCAT_PLAT)) {
                if (Dist2D(pMid, le.mid) < 96.0f) {
                    p.entnum = le.entnum;
                    break;
                }
            }
        }
        if (p.type == PortalType::Door && (p.flags & kPortalFlagButtonDoor)) {
            float bestBtnDist = 384.0f;
            for (const LiveBindEnt &le : liveEnts) {
                if (!(le.categories & BOT_ENTCAT_BUTTON)) {
                    continue;
                }
                const float d = Dist(p.start, le.mid);
                if (d < bestBtnDist) {
                    bestBtnDist = d;
                    p.triggerEntnum = le.entnum;
                }
            }
        }
    }
}

void NavGraph::UpdateDynamicPortals(const bot_world_bridge_t &bridge) {
    if (!bridge.read_entity || portals_.empty()) {
        return;
    }
    for (NavPortal &p : portals_) {
        if (p.type != PortalType::Door) {
            continue;
        }
        p.flags &= ~kPortalFlagDisabled;
        if (p.entnum > 0) {
            bot_entity_snapshot_t snap{};
            if (bridge.read_entity(bridge.user_data, p.entnum, &snap) && snap.inuse) {
                if (snap.is_locked_door) {
                    p.flags |= kPortalFlagDisabled;
                }
            }
        }
    }
}

bool NavGraph::SaveToBytes(std::vector<uint8_t> &outCompressed) const {
    if (!Ready()) {
        return false;
    }
    BinWriter w;
    w.Write(kCacheMagic);
    w.Write(kCacheVersion);
    w.Write(hull_);
    w.Write(geometryHash_);
    w.WriteVec(ground_.polys);
    w.WriteVec(ground_.neighbors);
    w.WriteVec(volume_.Cells());
    w.WriteVec(volume_.Edges());
    w.WriteVec(portals_);
    w.WriteVec(nodePortalIndices_);
    w.WriteVec(wccId_);
    w.WriteVec(sccId_);
    w.Write(wccCount_);
    w.Write(sccCount_);
    w.Write(sccWordsPerRow_);
    w.WriteVec(sccReachBits_);

    const uint32_t rawSize = static_cast<uint32_t>(w.buf.size());
    uLongf compBound = compressBound(rawSize);
    outCompressed.resize(8u + static_cast<size_t>(compBound));
    std::memcpy(outCompressed.data(), &kCacheMagic, 4u);
    std::memcpy(outCompressed.data() + 4u, &rawSize, 4u);

    if (compress2(outCompressed.data() + 8u, &compBound, w.buf.data(), rawSize, Z_BEST_SPEED) != Z_OK) {
        outCompressed.clear();
        return false;
    }
    outCompressed.resize(8u + static_cast<size_t>(compBound));
    return true;
}

bool NavGraph::LoadFromBytes(const uint8_t *data, size_t size, uint64_t expectedHash) {
    Clear();
    constexpr size_t kMaxRawBytes = 64u * 1024u * 1024u;
    if (!data || size <= 8u || size > kMaxRawBytes + 8u) {
        return false;
    }
    uint32_t magic = 0;
    uint32_t rawSize = 0;
    std::memcpy(&magic, data, 4u);
    std::memcpy(&rawSize, data + 4u, 4u);
    if (magic != kCacheMagic || rawSize == 0 || rawSize > kMaxRawBytes) {
        return false;
    }

    std::vector<uint8_t> raw(rawSize);
    uLongf destLen = rawSize;
    if (uncompress(raw.data(), &destLen, data + 8u, static_cast<uLong>(size - 8u)) != Z_OK ||
        destLen != rawSize) {
        return false;
    }

    auto isFiniteVec = [](const Vec3 &v) -> bool {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };

    BinReader r{raw.data(), raw.size()};
    uint32_t innerMagic = 0;
    uint32_t version = 0;
    uint8_t hullRaw = 0;
    if (!r.Read(innerMagic) || innerMagic != kCacheMagic) return false;
    if (!r.Read(version) || version != kCacheVersion) return false;
    if (!r.Read(hullRaw) || hullRaw >= static_cast<uint8_t>(NavHull::Count)) return false;

    NavGraph tmp;
    tmp.hull_ = static_cast<NavHull>(hullRaw);
    if (!r.Read(tmp.geometryHash_)) return false;
    if (expectedHash != 0 && tmp.geometryHash_ != expectedHash) return false;

    if (!r.ReadVec(tmp.ground_.polys, 65536u)) return false;
    if (!r.ReadVec(tmp.ground_.neighbors, 262144u)) return false;
    if (!r.ReadVec(tmp.volume_.Cells(), 65536u)) return false;
    if (!r.ReadVec(tmp.volume_.Edges(), 524288u)) return false;
    if (!r.ReadVec(tmp.portals_, 65536u)) return false;
    if (!r.ReadVec(tmp.nodePortalIndices_, 131072u)) return false;
    if (!r.ReadVec(tmp.wccId_, 131072u)) return false;
    if (!r.ReadVec(tmp.sccId_, 131072u)) return false;
    if (!r.Read(tmp.wccCount_) || !r.Read(tmp.sccCount_) || !r.Read(tmp.sccWordsPerRow_)) return false;
    if (!r.ReadVec(tmp.sccReachBits_, 65536u)) return false;
    if (r.remaining != 0) return false;

    const size_t groundCount = tmp.ground_.polys.size();
    const size_t volumeCount = tmp.volume_.Cells().size();
    const size_t totalNodes = groundCount + volumeCount;
    const size_t neighborCount = tmp.ground_.neighbors.size();
    const size_t volEdgeCount = tmp.volume_.Edges().size();
    const size_t portalCount = tmp.portals_.size();
    const size_t nodePortalCount = tmp.nodePortalIndices_.size();

    if (totalNodes == 0 || tmp.wccId_.size() != totalNodes || tmp.sccId_.size() != totalNodes) {
        return false;
    }

    for (const NavPoly &p : tmp.ground_.polys) {
        if (p.vertCount < 3u || p.vertCount > NavPoly::kMaxVerts) return false;
        if (!isFiniteVec(p.center) || !isFiniteVec(p.mins) || !isFiniteVec(p.maxs) ||
            !std::isfinite(p.rimPenalty) || p.rimPenalty < 0.0f) {
            return false;
        }
        if (p.mins.x > p.maxs.x || p.mins.y > p.maxs.y || p.mins.z > p.maxs.z) {
            return false;
        }
        for (uint8_t vi = 0; vi < p.vertCount; ++vi) {
            if (!isFiniteVec(p.verts[vi])) return false;
        }
        if (p.firstNeighbor > neighborCount || p.neighborCount > neighborCount - p.firstNeighbor) {
            return false;
        }
        if (p.firstPortal > nodePortalCount || p.portalCount > nodePortalCount - p.firstPortal) {
            return false;
        }
    }

    for (const NavPolyNeighbor &e : tmp.ground_.neighbors) {
        if (e.targetPoly < 0 || static_cast<size_t>(e.targetPoly) >= groundCount) return false;
        if (!isFiniteVec(e.edgeLeft) || !isFiniteVec(e.edgeRight) || !isFiniteVec(e.portalMid) ||
            !std::isfinite(e.cost) || e.cost < 0.0f) {
            return false;
        }
    }

    for (const NavVolumeCell &c : tmp.volume_.Cells()) {
        if (!isFiniteVec(c.center) || !std::isfinite(c.halfSize) || c.halfSize <= 0.0f) return false;
        if (c.firstNeighbor > volEdgeCount || c.neighborCount > volEdgeCount - c.firstNeighbor) {
            return false;
        }
        if (c.firstPortal > nodePortalCount || c.portalCount > nodePortalCount - c.firstPortal) {
            return false;
        }
    }

    for (const NavVolumeEdge &e : tmp.volume_.Edges()) {
        if (e.targetNode < 0 || static_cast<size_t>(e.targetNode) >= totalNodes) return false;
        if (!std::isfinite(e.cost) || e.cost < 0.0f) return false;
    }

    for (NavPortal &p : tmp.portals_) {
        if (p.fromNode < 0 || static_cast<size_t>(p.fromNode) >= totalNodes) return false;
        if (p.toNode < 0 || static_cast<size_t>(p.toNode) >= totalNodes) return false;
        if (static_cast<uint8_t>(p.type) > static_cast<uint8_t>(PortalType::WaterExit)) return false;
        if (!isFiniteVec(p.start) || !isFiniteVec(p.apex) || !isFiniteVec(p.end) ||
            !isFiniteVec(p.normal) || !isFiniteVec(p.entityMins) || !isFiniteVec(p.entityMaxs)) {
            return false;
        }
        if (!std::isfinite(p.cost) || p.cost < 0.0f ||
            !std::isfinite(p.dropHeight) || p.dropHeight < 0.0f ||
            !std::isfinite(p.jumpHeight) || p.jumpHeight < 0.0f) {
            return false;
        }
        p.targetName[sizeof(p.targetName) - 1] = '\0';
        p.entnum = -1;
        p.triggerEntnum = -1;
    }

    for (uint32_t pi : tmp.nodePortalIndices_) {
        if (pi >= portalCount) return false;
    }

    if (tmp.wccCount_ == 0 || tmp.sccCount_ == 0) {
        return false;
    }
    for (uint32_t cid : tmp.wccId_) {
        if (cid >= tmp.wccCount_) return false;
    }
    for (uint32_t sid : tmp.sccId_) {
        if (sid >= tmp.sccCount_) return false;
    }
    if (tmp.sccWordsPerRow_ > 0) {
        if (tmp.sccCount_ > kMaxExactSccBitset) return false;
        const uint32_t expectedWords = (tmp.sccCount_ + 63u) / 64u;
        if (tmp.sccWordsPerRow_ != expectedWords) return false;
        if (tmp.sccReachBits_.size() != static_cast<size_t>(tmp.sccCount_) * tmp.sccWordsPerRow_) {
            return false;
        }
    } else if (!tmp.sccReachBits_.empty()) {
        return false;
    }

    tmp.ground_.hull = tmp.hull_;
    if (!tmp.ground_.spatialGrid.Build(tmp.ground_.polys, 128.0f)) {
        return false;
    }
    tmp.volume_.RebuildLookup();
    if (!tmp.Ready()) {
        return false;
    }
    *this = std::move(tmp);
    return true;
}

} // namespace fntech2::bot
