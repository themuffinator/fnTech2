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

#include "nav_query.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace fntech2::bot {

namespace {

inline bot_path_link_t PortalTypeToPathLink(PortalType t) {
    switch (t) {
    case PortalType::WalkOffLedge: return BOT_LINK_WALK_OFF_LEDGE;
    case PortalType::LongJump:
    case PortalType::Pusher:       return BOT_LINK_LONG_JUMP;
    case PortalType::BarrierJump:
    case PortalType::WaterExit:    return BOT_LINK_BARRIER_JUMP;
    case PortalType::Plat:         return BOT_LINK_ELEVATOR;
    default:                       return BOT_LINK_WALK;
    }
}

inline uint32_t MakeRgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return static_cast<uint32_t>(r) |
           (static_cast<uint32_t>(g) << 8) |
           (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(a) << 24);
}

} // namespace

void NavQueryEngine::ReserveForGraph(const NavGraph &graph) {
    const size_t n = static_cast<size_t>(std::max(0, graph.TotalNodeCount()));
    if (visitedStamp_.size() < n) {
        visitedStamp_.assign(n, 0u);
        closedStamp_.assign(n, 0u);
        gScore_.assign(n, std::numeric_limits<float>::infinity());
        cameFrom_.assign(n, kInvalidNode);
        cameViaPortal_.assign(n, -1);
        candidateAtNode_.assign(n, -1);
        candidateStamp_.assign(n, 0u);
    }
    openHeap_.reserve(std::max<size_t>(256u, n / 4u));
    scratchNodeChain_.reserve(256u);
    scratchPortalChain_.reserve(256u);
}

void NavQueryEngine::NextStamp(int32_t nodeCount) {
    const size_t n = static_cast<size_t>(std::max(0, nodeCount));
    if (visitedStamp_.size() < n) {
        visitedStamp_.assign(n, 0u);
        closedStamp_.assign(n, 0u);
        gScore_.assign(n, std::numeric_limits<float>::infinity());
        cameFrom_.assign(n, kInvalidNode);
        cameViaPortal_.assign(n, -1);
        candidateAtNode_.assign(n, -1);
        candidateStamp_.assign(n, 0u);
    }
    ++curStamp_;
    if (curStamp_ == 0u) {
        std::fill(visitedStamp_.begin(), visitedStamp_.end(), 0u);
        std::fill(closedStamp_.begin(), closedStamp_.end(), 0u);
        curStamp_ = 1u;
    }
    openHeap_.clear();
}

void NavQueryEngine::HeapPush(float fScore, int32_t node) {
    openHeap_.push_back({fScore, node});
    size_t idx = openHeap_.size() - 1u;
    while (idx > 0u) {
        const size_t parent = (idx - 1u) >> 1;
        if (openHeap_[parent].fScore <= openHeap_[idx].fScore) {
            break;
        }
        std::swap(openHeap_[parent], openHeap_[idx]);
        idx = parent;
    }
}

NavQueryEngine::HeapItem NavQueryEngine::HeapPop() {
    HeapItem top = openHeap_[0];
    openHeap_[0] = openHeap_.back();
    openHeap_.pop_back();
    const size_t n = openHeap_.size();
    size_t idx = 0u;
    while (true) {
        const size_t left = (idx << 1) + 1u;
        const size_t right = left + 1u;
        size_t smallest = idx;
        if (left < n && openHeap_[left].fScore < openHeap_[smallest].fScore) {
            smallest = left;
        }
        if (right < n && openHeap_[right].fScore < openHeap_[smallest].fScore) {
            smallest = right;
        }
        if (smallest == idx) {
            break;
        }
        std::swap(openHeap_[idx], openHeap_[smallest]);
        idx = smallest;
    }
    return top;
}

bool NavQueryEngine::IsNodePassable(const NavGraph &graph, int32_t node, const NavQueryFilter &filter) const {
    if (filter.ignoreNodeFlags) {
        return true;
    }
    if (graph.IsGroundNode(node)) {
        const NavPoly &p = graph.Ground().polys[static_cast<size_t>(node)];
        if (filter.avoidHazards && (p.flags & (kPolyFlagLava | kPolyFlagSlime))) {
            return false;
        }
        if ((filter.pathFlags & (BOT_PFLAG_WALK | BOT_PFLAG_WATER)) == BOT_PFLAG_WATER) {
            return (p.flags & kPolyFlagWater) != 0;
        }
        if ((p.flags & kPolyFlagWater) && !(filter.pathFlags & BOT_PFLAG_WATER)) {
            return false;
        }
        return (filter.pathFlags & BOT_PFLAG_WALK) != 0;
    }
    if (graph.IsVolumeNode(node)) {
        const NavVolumeCell &c = graph.Volume().Cells()[static_cast<size_t>(node - graph.GroundNodeCount())];
        if (c.contents & BOT_CONTENTS_WATER) {
            return (filter.pathFlags & BOT_PFLAG_WATER) != 0;
        }
        /* Open-air volume cells: only for swimming/flying requests or ignoreNodeFlags */
        return (filter.pathFlags & BOT_PFLAG_WATER) != 0 && !(filter.pathFlags & BOT_PFLAG_WALK);
    }
    return false;
}

bool NavQueryEngine::IsPortalPassable(const NavPortal &portal, const NavQueryFilter &filter) const {
    if (portal.flags & kPortalFlagDisabled) {
        return false;
    }
    if (filter.ignoreNodeFlags) {
        return true;
    }
    if ((portal.flags & kPortalFlagStrafeJump) && !filter.allowStrafeJump) {
        return false;
    }

    switch (portal.type) {
    case PortalType::Walk:
    case PortalType::Door:
    case PortalType::Teleport:
    case PortalType::Ladder:
    case PortalType::Pusher:
        return (filter.pathFlags & BOT_PFLAG_WALK) != 0;
    case PortalType::Plat:
        return (filter.pathFlags & BOT_PFLAG_ELEVATOR) != 0;
    case PortalType::WalkOffLedge:
        if (!(filter.pathFlags & BOT_PFLAG_WALK_OFF_LEDGE)) return false;
        if (filter.maxDropHeight > 0.0f && portal.dropHeight > filter.maxDropHeight) return false;
        return true;
    case PortalType::BarrierJump:
        if (!(filter.pathFlags & BOT_PFLAG_BARRIER_JUMP)) return false;
        if (filter.maxJumpHeight > 0.0f && portal.jumpHeight > filter.maxJumpHeight) return false;
        return true;
    case PortalType::LongJump:
        return (filter.pathFlags & BOT_PFLAG_LONG_JUMP) != 0;
    case PortalType::WaterEntry:
    case PortalType::WaterExit:
        return (filter.pathFlags & BOT_PFLAG_WATER) != 0;
    }
    return true;
}

bool NavQueryEngine::IsShortcutSafe(const bot_world_bridge_t &bridge,
                                    const Vec3 &fromGround,
                                    const Vec3 &toGround,
                                    float sampleSpacing) const {
    if (!bridge.trace) {
        return true;
    }

    const Vec3 delta = toGround - fromGround;
    const float horiz = delta.Length2D();
    if (horiz < 8.0f) {
        return std::fabs(delta.z) <= kStepSize;
    }
    /* Reject steep vertical risers or drops over short horizontal run */
    if (delta.z > kStepSize && (delta.z / horiz) > 0.65f) {
        return false;
    }

    /* 1. Swept player AABB trace elevated by step height (also clears Recast ch quantization) */
    const Vec3 startOrg{fromGround.x, fromGround.y, fromGround.z - kPlayerMinsZ + 4.0f};
    const Vec3 endOrg{toGround.x, toGround.y, toGround.z - kPlayerMinsZ + 4.0f};
    float s[3], e[3], mn[3], mx[3];
    kPlayerMins.ToArray(mn);
    kPlayerStandMaxs.ToArray(mx);

    const Vec3 raisedStart = startOrg + Vec3{0.0f, 0.0f, kStepSize * 0.5f};
    const Vec3 raisedEnd = endOrg + Vec3{0.0f, 0.0f, kStepSize * 0.5f};
    raisedStart.ToArray(s);
    raisedEnd.ToArray(e);
    const bot_trace_t sweep = bridge.trace(bridge.user_data, s, mn, mx, e, -1, BOT_MASK_DEADSOLID);
    if (sweep.startsolid || sweep.allsolid || sweep.fraction < 0.99f) {
        return false;
    }

    /* 2. Sample ground support & hazards along the chord:
     *    reject pits deeper than kStepSize, lava/slime floors, unclimbed risers, or rims. */
    const float spacing = std::max(24.0f, sampleSpacing);
    const int steps = std::max(2, std::min(32, static_cast<int>(std::ceil(horiz / spacing))));
    float prevFloorZ = fromGround.z;
    const float probeMn[3] = {-12.0f, -12.0f, 0.0f};
    const float probeMx[3] = {12.0f, 12.0f, 4.0f};

    for (int i = 1; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const Vec3 sample = Lerp(fromGround, toGround, t);
        const Vec3 top{sample.x, sample.y, std::max(sample.z, prevFloorZ) + kStepSize + 8.0f};
        const Vec3 bot{sample.x, sample.y, std::min(sample.z, prevFloorZ) - kStepSize - 16.0f};
        float ps[3], pe[3];
        top.ToArray(ps);
        bot.ToArray(pe);

        const bot_trace_t floorTr = bridge.trace(bridge.user_data, ps, probeMn, probeMx, pe, -1, BOT_MASK_DEADSOLID);
        if (floorTr.startsolid || floorTr.allsolid || floorTr.fraction >= 1.0f) {
            return false; /* pit deeper than step height or ceiling blockage */
        }
        if (floorTr.plane_normal[2] < kMinStepNormal) {
            return false; /* steep overhang / non-walkable slope */
        }

        const float floorZ = floorTr.endpos[2];
        /* Reject unclimbed upward step or sudden drop deeper than step height */
        if (floorZ - prevFloorZ > kStepSize + 1.0f) {
            return false;
        }
        if (prevFloorZ - floorZ > kStepSize + 6.0f) {
            return false;
        }

        if (bridge.point_contents) {
            float hp[3] = {sample.x, sample.y, floorZ + 4.0f};
            if (bridge.point_contents(bridge.user_data, hp) & BOT_MASK_HAZARD) {
                return false; /* pain/lava/slime floor */
            }
        }
        prevFloorZ = floorZ;
    }

    return true;
}

void NavQueryEngine::SafeStringPull(const bot_world_bridge_t &bridge,
                                    const NavGraph &graph,
                                    std::vector<NavWaypoint> &waypoints) const {
    if (waypoints.size() <= 2) {
        return;
    }

    /* In-place compaction: writeIdx <= anchor always holds -> ZERO heap allocations */
    size_t writeIdx = 1;
    size_t anchor = 0;
    while (anchor + 1 < waypoints.size()) {
        const NavWaypoint &a = waypoints[anchor];
        /* Never skip over an explicit transport/portal or volume domain transition */
        if (a.inVolume || waypoints[anchor + 1].portalIndex >= 0 || waypoints[anchor + 1].inVolume) {
            waypoints[writeIdx++] = waypoints[anchor + 1];
            ++anchor;
            continue;
        }

        size_t bestNext = anchor + 1;
        const size_t maxLookahead = std::min(waypoints.size() - 1, anchor + 12);
        int checks = 0;

        for (size_t cand = maxLookahead; cand > anchor + 1 && checks < 4; --cand) {
            if (Dist2DSq(a.pos, waypoints[cand].pos) > 512.0f * 512.0f) {
                continue;
            }
            /* Ensure no portal, hazard, crouch ceiling, or volume transition lies in (anchor..cand] */
            bool segmentEligible = true;
            bool hasRim = false;
            for (size_t k = anchor + 1; k <= cand; ++k) {
                if (waypoints[k].portalIndex >= 0 || waypoints[k].inVolume) {
                    segmentEligible = false;
                    break;
                }
                if (graph.IsGroundNode(waypoints[k].node)) {
                    const uint16_t fl = graph.Ground().polys[static_cast<size_t>(waypoints[k].node)].flags;
                    if (fl & (kPolyFlagCrouch | kPolyFlagLava | kPolyFlagSlime | kPolyFlagDoorway)) {
                        segmentEligible = false;
                        break;
                    }
                    if (fl & kPolyFlagRim) {
                        hasRim = true;
                    }
                }
            }
            if (!segmentEligible) {
                continue;
            }
            ++checks;
            const float spacing = (!hasRim && std::fabs(a.pos.z - waypoints[cand].pos.z) <= kStepSize)
                                      ? 48.0f
                                      : 24.0f;
            if (IsShortcutSafe(bridge, a.pos, waypoints[cand].pos, spacing)) {
                bestNext = cand;
                break;
            }
        }

        waypoints[writeIdx++] = waypoints[bestNext];
        anchor = bestNext;
    }

    waypoints.resize(writeIdx);
}

bool NavQueryEngine::FindPath(const NavGraph &graph,
                              const bot_world_bridge_t &bridge,
                              const Vec3 &startPos,
                              const Vec3 &goalPos,
                              const NavQueryFilter &filter,
                              float searchRadius,
                              float minHeight,
                              float maxHeight,
                              float arriveDist,
                              bot_nav_stats_t *stats,
                              NavPathResult &outResult) {
    outResult.waypoints.clear();
    outResult.totalCost = 0.0f;

    if (!graph.Ready()) {
        outResult.returnCode = BOT_PATH_NO_NAV_AVAILABLE;
        return false;
    }

    if (!filter.ignoreNodeFlags && (filter.pathFlags & (BOT_PFLAG_WALK | BOT_PFLAG_WATER)) == 0) {
        outResult.returnCode = BOT_PATH_MISSING_WALK_OR_SWIM_FLAG;
        return false;
    }

    if (stats) {
        ++stats->path_searches;
    }

    Vec3 startSnap{}, goalSnap{};
    const int32_t startNode = graph.FindNearestNode(
        startPos, searchRadius, minHeight, maxHeight, filter.pathFlags, filter.ignoreNodeFlags, &startSnap);
    if (startNode == kInvalidNode) {
        outResult.returnCode = BOT_PATH_NO_START_NODE;
        return false;
    }

    const int32_t goalNode = graph.FindNearestNode(
        goalPos, searchRadius, minHeight, maxHeight, filter.pathFlags, filter.ignoreNodeFlags, &goalSnap);
    if (goalNode == kInvalidNode) {
        outResult.returnCode = BOT_PATH_NO_GOAL_NODE;
        return false;
    }

    const float startGoalDist = Dist(startPos, goalPos);
    if ((arriveDist > 0.0f && startGoalDist <= arriveDist) ||
        (startNode == goalNode && startGoalDist <= std::max(arriveDist, 32.0f))) {
        outResult.returnCode = BOT_PATH_REACHED_GOAL;
        outResult.totalCost = startGoalDist;
        outResult.waypoints.push_back({goalPos, goalNode, -1, PortalType::Walk, graph.IsVolumeNode(goalNode)});
        return true;
    }

    if (startNode == goalNode) {
        outResult.returnCode = BOT_PATH_IN_PROGRESS;
        outResult.totalCost = startGoalDist;
        const bool inVol = graph.IsVolumeNode(goalNode);
        outResult.waypoints.push_back({startSnap, startNode, -1, PortalType::Walk, inVol});
        outResult.waypoints.push_back({goalSnap, goalNode, -1, PortalType::Walk, inVol});
        return true;
    }

    /* O(1) WCC + SCC directed reachability quick-reject before running A* */
    if (!graph.CanPossiblyReach(startNode, goalNode)) {
        if (stats) {
            ++stats->quick_rejects;
        }
        outResult.returnCode = BOT_PATH_NO_PATH_FOUND;
        return false;
    }

    const int32_t N = graph.TotalNodeCount();
    const int32_t groundCount = graph.GroundNodeCount();
    NextStamp(N);

    visitedStamp_[static_cast<size_t>(startNode)] = curStamp_;
    gScore_[static_cast<size_t>(startNode)] = 0.0f;
    cameFrom_[static_cast<size_t>(startNode)] = kInvalidNode;
    cameViaPortal_[static_cast<size_t>(startNode)] = -1;
    HeapPush(Dist(startSnap, goalSnap), startNode);

    bool found = false;
    uint32_t expanded = 0;
    constexpr uint32_t kMaxExpansions = 16384u;

    while (!openHeap_.empty() && expanded < kMaxExpansions) {
        const HeapItem cur = HeapPop();
        const int32_t u = cur.node;
        if (closedStamp_[static_cast<size_t>(u)] == curStamp_) {
            continue;
        }
        closedStamp_[static_cast<size_t>(u)] = curStamp_;
        ++expanded;

        if (u == goalNode) {
            found = true;
            break;
        }

        const float gU = gScore_[static_cast<size_t>(u)];

        auto relaxEdge = [&](int32_t v, float edgeCost, int32_t portalIdx) {
            if (v < 0 || v >= N || closedStamp_[static_cast<size_t>(v)] == curStamp_) {
                return;
            }
            if (v != goalNode && !IsNodePassable(graph, v, filter)) {
                return;
            }
            const float candG = gU + edgeCost;
            if (visitedStamp_[static_cast<size_t>(v)] != curStamp_ || candG < gScore_[static_cast<size_t>(v)]) {
                visitedStamp_[static_cast<size_t>(v)] = curStamp_;
                gScore_[static_cast<size_t>(v)] = candG;
                cameFrom_[static_cast<size_t>(v)] = u;
                cameViaPortal_[static_cast<size_t>(v)] = portalIdx;
                const float h = Dist(graph.NodePosition(v), goalSnap);
                HeapPush(candG + h, v);
            }
        };

        if (u < groundCount) {
            const NavPoly &poly = graph.Ground().polys[static_cast<size_t>(u)];
            for (uint16_t i = 0; i < poly.neighborCount; ++i) {
                const NavPolyNeighbor &nb = graph.Ground().neighbors[poly.firstNeighbor + i];
                relaxEdge(nb.targetPoly, nb.cost, -1);
            }
            for (uint16_t i = 0; i < poly.portalCount; ++i) {
                const uint32_t pIdx = graph.NodePortalIndices()[poly.firstPortal + i];
                const NavPortal &portal = graph.Portals()[pIdx];
                if (IsPortalPassable(portal, filter)) {
                    relaxEdge(portal.toNode, portal.cost, static_cast<int32_t>(pIdx));
                }
            }
        } else {
            const NavVolumeCell &cell = graph.Volume().Cells()[static_cast<size_t>(u - groundCount)];
            for (uint16_t i = 0; i < cell.neighborCount; ++i) {
                const NavVolumeEdge &e = graph.Volume().Edges()[cell.firstNeighbor + i];
                relaxEdge(e.targetNode, e.cost, -1);
            }
            for (uint16_t i = 0; i < cell.portalCount; ++i) {
                const uint32_t pIdx = graph.NodePortalIndices()[cell.firstPortal + i];
                const NavPortal &portal = graph.Portals()[pIdx];
                if (IsPortalPassable(portal, filter)) {
                    relaxEdge(portal.toNode, portal.cost, static_cast<int32_t>(pIdx));
                }
            }
        }
    }

    if (stats) {
        stats->nodes_expanded += expanded;
        ++stats->search_ticks;
    }

    if (!found) {
        outResult.returnCode = BOT_PATH_NO_PATH_FOUND;
        return false;
    }

    /* Reconstruct raw node + portal sequence */
    scratchNodeChain_.clear();
    scratchPortalChain_.clear();
    for (int32_t cur = goalNode; cur != kInvalidNode; cur = cameFrom_[static_cast<size_t>(cur)]) {
        scratchNodeChain_.push_back(cur);
        scratchPortalChain_.push_back(cameViaPortal_[static_cast<size_t>(cur)]);
        if (scratchNodeChain_.size() > static_cast<size_t>(N)) {
            break;
        }
    }
    std::reverse(scratchNodeChain_.begin(), scratchNodeChain_.end());
    std::reverse(scratchPortalChain_.begin(), scratchPortalChain_.end());

    outResult.totalCost = gScore_[static_cast<size_t>(goalNode)];
    outResult.waypoints.reserve(scratchNodeChain_.size() + 2u);
    outResult.waypoints.push_back({startSnap, startNode, -1, PortalType::Walk, graph.IsVolumeNode(startNode)});

    for (size_t i = 1; i < scratchNodeChain_.size(); ++i) {
        const int32_t prevNode = scratchNodeChain_[i - 1];
        const int32_t curNode = scratchNodeChain_[i];
        const int32_t pIdx = scratchPortalChain_[i];

        if (pIdx >= 0) {
            const NavPortal &portal = graph.Portals()[static_cast<size_t>(pIdx)];
            /* Emit explicit takeoff -> landing points preserving portal identity */
            outResult.waypoints.push_back({portal.start, prevNode, -1, PortalType::Walk, graph.IsVolumeNode(prevNode)});
            outResult.waypoints.push_back({portal.end, curNode, pIdx, portal.type, graph.IsVolumeNode(curNode)});
        } else if (prevNode < groundCount && curNode < groundCount) {
            /* Shared polygon portal edge midpoint (pulled slightly inland on rim polys) */
            const NavPoly &prevPoly = graph.Ground().polys[static_cast<size_t>(prevNode)];
            Vec3 wpPos = graph.NodePosition(curNode);
            for (uint16_t ni = 0; ni < prevPoly.neighborCount; ++ni) {
                const NavPolyNeighbor &nb = graph.Ground().neighbors[prevPoly.firstNeighbor + ni];
                if (nb.targetPoly == curNode) {
                    wpPos = nb.portalMid;
                    break;
                }
            }
            outResult.waypoints.push_back({wpPos, curNode, -1, PortalType::Walk, false});
        } else {
            outResult.waypoints.push_back({graph.NodePosition(curNode), curNode, -1, PortalType::Walk, graph.IsVolumeNode(curNode)});
        }
    }

    if (Dist(outResult.waypoints.back().pos, goalSnap) > 12.0f) {
        outResult.waypoints.push_back({goalSnap, goalNode, -1, PortalType::Walk, graph.IsVolumeNode(goalNode)});
    }

    SafeStringPull(bridge, graph, outResult.waypoints);

    outResult.returnCode = filter.ignoreNodeFlags ? BOT_PATH_RAW_PATH_FOUND : BOT_PATH_IN_PROGRESS;
    if (!filter.ignoreNodeFlags && outResult.waypoints.size() >= 2 && outResult.waypoints[1].portalIndex >= 0) {
        outResult.returnCode = BOT_PATH_TRAVERSAL_PENDING;
    }
    return true;
}

bool NavQueryEngine::SelectBestCandidate(const NavGraph &graph,
                                         int32_t startNode,
                                         const NavQueryFilter &filter,
                                         const NavCostCandidate *candidates,
                                         size_t candidateCount,
                                         float maxSearchCost,
                                         bot_nav_stats_t *stats,
                                         NavCandidateResult &outBest) {
    outBest = {};
    if (!graph.Ready() || !candidates || candidateCount == 0) {
        return false;
    }

    const int32_t N = graph.TotalNodeCount();
    const int32_t groundCount = graph.GroundNodeCount();
    if (startNode < 0 || startNode >= N) {
        return false;
    }

    NextStamp(N);
    ++curCandStamp_;
    if (curCandStamp_ == 0u) {
        std::fill(candidateStamp_.begin(), candidateStamp_.end(), 0u);
        curCandStamp_ = 1u;
    }

    /* Register reachable candidates via WCC/SCC quick-filter & compute global upper bound */
    float maxWeight = 0.0f;
    float minExtra = std::numeric_limits<float>::max();
    size_t liveCandidates = 0;

    for (size_t i = 0; i < candidateCount; ++i) {
        const NavCostCandidate &c = candidates[i];
        if (c.weight <= 0.0f || c.node < 0 || c.node >= N) {
            continue;
        }
        if (!graph.CanPossiblyReach(startNode, c.node)) {
            if (stats) ++stats->quick_rejects;
            continue;
        }
        /* If multiple candidates share a node, keep the higher-weight one */
        if (candidateStamp_[static_cast<size_t>(c.node)] == curCandStamp_) {
            const int32_t prevIdx = candidateAtNode_[static_cast<size_t>(c.node)];
            if (candidates[static_cast<size_t>(prevIdx)].weight >= c.weight) {
                continue;
            }
        } else {
            candidateStamp_[static_cast<size_t>(c.node)] = curCandStamp_;
            ++liveCandidates;
        }
        candidateAtNode_[static_cast<size_t>(c.node)] = static_cast<int32_t>(i);
        maxWeight = std::max(maxWeight, c.weight);
        minExtra = std::min(minExtra, std::max(1.0f, c.extraCost));
    }

    if (liveCandidates == 0) {
        return false;
    }

    if (stats) {
        ++stats->field_searches;
    }

    visitedStamp_[static_cast<size_t>(startNode)] = curStamp_;
    gScore_[static_cast<size_t>(startNode)] = 0.0f;
    cameFrom_[static_cast<size_t>(startNode)] = kInvalidNode;
    cameViaPortal_[static_cast<size_t>(startNode)] = -1;
    HeapPush(0.0f, startNode);

    uint32_t expanded = 0;
    size_t evaluated = 0;

    while (!openHeap_.empty()) {
        const HeapItem cur = HeapPop();
        const int32_t u = cur.node;
        const float routeCost = cur.fScore;

        if (closedStamp_[static_cast<size_t>(u)] == curStamp_) {
            continue;
        }
        if (maxSearchCost > 0.0f && routeCost > maxSearchCost) {
            break;
        }

        /* Branch-and-bound early exit:
         * Every remaining unpopped node has cost >= routeCost, so its score is bounded
         * above by maxWeight / (routeCost + minExtra). Once <= best score, stop! */
        if (outBest.candidateIndex >= 0) {
            const float upperBound = maxWeight / (routeCost + minExtra);
            if (upperBound <= outBest.score) {
                break;
            }
        }

        closedStamp_[static_cast<size_t>(u)] = curStamp_;
        ++expanded;

        if (candidateStamp_[static_cast<size_t>(u)] == curCandStamp_) {
            const int32_t idx = candidateAtNode_[static_cast<size_t>(u)];
            const NavCostCandidate &c = candidates[static_cast<size_t>(idx)];
            const float denom = routeCost + std::max(1.0f, c.extraCost);
            const float score = c.weight / denom;
            if (score > outBest.score) {
                outBest.candidateIndex = idx;
                outBest.userTag = c.userTag;
                outBest.node = u;
                outBest.routeCost = routeCost;
                outBest.score = score;
            }
            ++evaluated;
            if (evaluated >= liveCandidates) {
                break;
            }
        }

        auto relax = [&](int32_t v, float edgeCost, int32_t portalIdx) {
            if (v < 0 || v >= N || closedStamp_[static_cast<size_t>(v)] == curStamp_) {
                return;
            }
            if (!IsNodePassable(graph, v, filter)) {
                return;
            }
            const float candG = routeCost + edgeCost;
            if (maxSearchCost > 0.0f && candG > maxSearchCost) {
                return;
            }
            if (visitedStamp_[static_cast<size_t>(v)] != curStamp_ || candG < gScore_[static_cast<size_t>(v)]) {
                visitedStamp_[static_cast<size_t>(v)] = curStamp_;
                gScore_[static_cast<size_t>(v)] = candG;
                cameFrom_[static_cast<size_t>(v)] = u;
                cameViaPortal_[static_cast<size_t>(v)] = portalIdx;
                HeapPush(candG, v);
            }
        };

        if (u < groundCount) {
            const NavPoly &poly = graph.Ground().polys[static_cast<size_t>(u)];
            for (uint16_t i = 0; i < poly.neighborCount; ++i) {
                const NavPolyNeighbor &nb = graph.Ground().neighbors[poly.firstNeighbor + i];
                relax(nb.targetPoly, nb.cost, -1);
            }
            for (uint16_t i = 0; i < poly.portalCount; ++i) {
                const int32_t pIdx = graph.NodePortalIndices()[poly.firstPortal + i];
                const NavPortal &portal = graph.Portals()[static_cast<size_t>(pIdx)];
                if (IsPortalPassable(portal, filter)) {
                    relax(portal.toNode, portal.cost, pIdx);
                }
            }
        } else {
            const NavVolumeCell &cell = graph.Volume().Cells()[static_cast<size_t>(u - groundCount)];
            for (uint16_t i = 0; i < cell.neighborCount; ++i) {
                const NavVolumeEdge &e = graph.Volume().Edges()[cell.firstNeighbor + i];
                relax(e.targetNode, e.cost, -1);
            }
            for (uint16_t i = 0; i < cell.portalCount; ++i) {
                const int32_t pIdx = graph.NodePortalIndices()[cell.firstPortal + i];
                const NavPortal &portal = graph.Portals()[static_cast<size_t>(pIdx)];
                if (IsPortalPassable(portal, filter)) {
                    relax(portal.toNode, portal.cost, pIdx);
                }
            }
        }
    }

    if (stats) {
        stats->nodes_expanded += expanded;
        ++stats->search_ticks;
    }

    return outBest.candidateIndex >= 0;
}

bool NavQueryEngine::ReconstructLastCandidatePath(const NavGraph &graph,
                                                  const bot_world_bridge_t &bridge,
                                                  const Vec3 &startPos,
                                                  int32_t startNode,
                                                  const Vec3 &goalPos,
                                                  int32_t goalNode,
                                                  const NavQueryFilter &filter,
                                                  NavPathResult &outResult) {
    outResult.waypoints.clear();
    outResult.totalCost = 0.0f;
    outResult.returnCode = BOT_PATH_NO_PATH_FOUND;

    const int32_t N = graph.TotalNodeCount();
    const int32_t groundCount = graph.GroundNodeCount();
    if (!graph.Ready() || startNode < 0 || startNode >= N || goalNode < 0 || goalNode >= N) {
        return false;
    }
    if (visitedStamp_[static_cast<size_t>(goalNode)] != curStamp_) {
        return false;
    }

    scratchNodeChain_.clear();
    scratchPortalChain_.clear();
    for (int32_t cur = goalNode; cur != kInvalidNode; cur = cameFrom_[static_cast<size_t>(cur)]) {
        scratchNodeChain_.push_back(cur);
        scratchPortalChain_.push_back(cameViaPortal_[static_cast<size_t>(cur)]);
        if (scratchNodeChain_.size() > static_cast<size_t>(N)) {
            break;
        }
    }
    if (scratchNodeChain_.empty() || scratchNodeChain_.back() != startNode) {
        return false;
    }
    std::reverse(scratchNodeChain_.begin(), scratchNodeChain_.end());
    std::reverse(scratchPortalChain_.begin(), scratchPortalChain_.end());

    outResult.totalCost = gScore_[static_cast<size_t>(goalNode)];
    outResult.waypoints.reserve(scratchNodeChain_.size() + 2u);
    outResult.waypoints.push_back({startPos, startNode, -1, PortalType::Walk, graph.IsVolumeNode(startNode)});

    for (size_t i = 1; i < scratchNodeChain_.size(); ++i) {
        const int32_t prevNode = scratchNodeChain_[i - 1];
        const int32_t curNode = scratchNodeChain_[i];
        const int32_t pIdx = scratchPortalChain_[i];

        if (pIdx >= 0) {
            const NavPortal &portal = graph.Portals()[static_cast<size_t>(pIdx)];
            outResult.waypoints.push_back({portal.start, prevNode, -1, PortalType::Walk, graph.IsVolumeNode(prevNode)});
            outResult.waypoints.push_back({portal.end, curNode, pIdx, portal.type, graph.IsVolumeNode(curNode)});
        } else if (prevNode < groundCount && curNode < groundCount) {
            const NavPoly &prevPoly = graph.Ground().polys[static_cast<size_t>(prevNode)];
            Vec3 wpPos = graph.NodePosition(curNode);
            for (uint16_t ni = 0; ni < prevPoly.neighborCount; ++ni) {
                const NavPolyNeighbor &nb = graph.Ground().neighbors[prevPoly.firstNeighbor + ni];
                if (nb.targetPoly == curNode) {
                    wpPos = nb.portalMid;
                    break;
                }
            }
            outResult.waypoints.push_back({wpPos, curNode, -1, PortalType::Walk, false});
        } else {
            outResult.waypoints.push_back({graph.NodePosition(curNode), curNode, -1, PortalType::Walk, graph.IsVolumeNode(curNode)});
        }
    }

    if (Dist(outResult.waypoints.back().pos, goalPos) > 12.0f) {
        outResult.waypoints.push_back({goalPos, goalNode, -1, PortalType::Walk, graph.IsVolumeNode(goalNode)});
    }

    SafeStringPull(bridge, graph, outResult.waypoints);

    outResult.returnCode = filter.ignoreNodeFlags ? BOT_PATH_RAW_PATH_FOUND : BOT_PATH_IN_PROGRESS;
    if (!filter.ignoreNodeFlags && outResult.waypoints.size() >= 2 && outResult.waypoints[1].portalIndex >= 0) {
        outResult.returnCode = BOT_PATH_TRAVERSAL_PENDING;
    }
    return true;
}

void NavQueryEngine::BuildCostField(const NavGraph &graph,
                                    int32_t startNode,
                                    const NavQueryFilter &filter,
                                    float maxSearchCost,
                                    bot_nav_stats_t *stats) {
    const int32_t N = graph.TotalNodeCount();
    const int32_t groundCount = graph.GroundNodeCount();
    if (!graph.Ready() || startNode < 0 || startNode >= N) {
        return;
    }

    NextStamp(N);
    if (stats) {
        ++stats->field_searches;
    }

    visitedStamp_[static_cast<size_t>(startNode)] = curStamp_;
    gScore_[static_cast<size_t>(startNode)] = 0.0f;
    cameFrom_[static_cast<size_t>(startNode)] = kInvalidNode;
    cameViaPortal_[static_cast<size_t>(startNode)] = -1;
    HeapPush(0.0f, startNode);

    uint32_t expanded = 0;
    while (!openHeap_.empty()) {
        const HeapItem cur = HeapPop();
        const int32_t u = cur.node;
        const float routeCost = cur.fScore;
        if (closedStamp_[static_cast<size_t>(u)] == curStamp_) {
            continue;
        }
        if (maxSearchCost > 0.0f && routeCost > maxSearchCost) {
            break;
        }
        closedStamp_[static_cast<size_t>(u)] = curStamp_;
        ++expanded;

        auto relax = [&](int32_t v, float edgeCost) {
            if (v < 0 || v >= N || closedStamp_[static_cast<size_t>(v)] == curStamp_) {
                return;
            }
            if (!IsNodePassable(graph, v, filter)) {
                return;
            }
            const float candG = routeCost + edgeCost;
            if (maxSearchCost > 0.0f && candG > maxSearchCost) {
                return;
            }
            if (visitedStamp_[static_cast<size_t>(v)] != curStamp_ || candG < gScore_[static_cast<size_t>(v)]) {
                visitedStamp_[static_cast<size_t>(v)] = curStamp_;
                gScore_[static_cast<size_t>(v)] = candG;
                HeapPush(candG, v);
            }
        };

        if (u < groundCount) {
            const NavPoly &poly = graph.Ground().polys[static_cast<size_t>(u)];
            for (uint16_t i = 0; i < poly.neighborCount; ++i) {
                const NavPolyNeighbor &nb = graph.Ground().neighbors[poly.firstNeighbor + i];
                relax(nb.targetPoly, nb.cost);
            }
            for (uint16_t i = 0; i < poly.portalCount; ++i) {
                const NavPortal &portal = graph.Portals()[graph.NodePortalIndices()[poly.firstPortal + i]];
                if (IsPortalPassable(portal, filter)) {
                    relax(portal.toNode, portal.cost);
                }
            }
        } else {
            const NavVolumeCell &cell = graph.Volume().Cells()[static_cast<size_t>(u - groundCount)];
            for (uint16_t i = 0; i < cell.neighborCount; ++i) {
                const NavVolumeEdge &e = graph.Volume().Edges()[cell.firstNeighbor + i];
                relax(e.targetNode, e.cost);
            }
            for (uint16_t i = 0; i < cell.portalCount; ++i) {
                const NavPortal &portal = graph.Portals()[graph.NodePortalIndices()[cell.firstPortal + i]];
                if (IsPortalPassable(portal, filter)) {
                    relax(portal.toNode, portal.cost);
                }
            }
        }
    }

    if (stats) {
        stats->nodes_expanded += expanded;
        ++stats->search_ticks;
    }
}

float NavQueryEngine::LastRouteCost(int32_t node) const {
    if (node < 0 || static_cast<size_t>(node) >= visitedStamp_.size()) {
        return std::numeric_limits<float>::infinity();
    }
    if (visitedStamp_[static_cast<size_t>(node)] != curStamp_) {
        return std::numeric_limits<float>::infinity();
    }
    return gScore_[static_cast<size_t>(node)];
}

bool NavQueryEngine::ExecuteGetPathToGoal(const NavGraph &graph,
                                          const bot_world_bridge_t &bridge,
                                          const bot_path_request_t &request,
                                          bot_nav_stats_t *stats,
                                          bot_path_info_t &outInfo) {
    std::memset(&outInfo, 0, sizeof(outInfo));

    NavQueryFilter filter{};
    filter.pathFlags = request.path_flags;
    filter.ignoreNodeFlags = request.ignore_node_flags;
    filter.maxDropHeight = request.drop_height;
    filter.maxJumpHeight = request.jump_height;
    filter.allowStrafeJump = false;
    filter.avoidHazards = !request.ignore_node_flags;

    const Vec3 startPos{request.start};
    const Vec3 goalPos{request.goal};

    if (!request.ignore_node_flags && bridge.point_contents) {
        if (bridge.point_contents(bridge.user_data, request.start) & BOT_MASK_SOLID) {
            outInfo.return_code = BOT_PATH_INVALID_START;
            return false;
        }
        if (bridge.point_contents(bridge.user_data, request.goal) & BOT_MASK_SOLID) {
            outInfo.return_code = BOT_PATH_INVALID_GOAL;
            return false;
        }
    }

    NavPathResult &result = monsterPathScratch_;
    result.waypoints.clear();
    result.totalCost = 0.0f;
    result.returnCode = BOT_PATH_NO_PATH_FOUND;
    const bool ok = FindPath(
        graph, bridge, startPos, goalPos, filter,
        request.radius > 0.0f ? request.radius : 512.0f,
        request.min_height > 0.0f ? request.min_height : 96.0f,
        request.max_height > 0.0f ? request.max_height : 96.0f,
        request.move_dist,
        stats, result);

    outInfo.return_code = result.returnCode;
    outInfo.path_dist_sqr = result.totalCost * result.totalCost;

    if (!ok) {
        return false;
    }

    /* Write raw points if caller requested them (e.g., campaign compass / POI) */
    if (request.pos_array && request.pos_capacity > 0) {
        int32_t written = 0;
        for (const NavWaypoint &wp : result.waypoints) {
            if (written < request.pos_capacity) {
                wp.pos.ToArray(request.pos_array[written]);
            }
            ++written;
        }
        outInfo.num_path_points = written;
    }

    if (result.waypoints.size() >= 2) {
        const size_t firstIdx = (Dist(startPos, result.waypoints[0].pos) < 24.0f) ? 1u : 0u;
        result.waypoints[firstIdx].pos.ToArray(outInfo.first_move_point);
        if (firstIdx + 1u < result.waypoints.size()) {
            result.waypoints[firstIdx + 1u].pos.ToArray(outInfo.second_move_point);
            outInfo.path_link_type = PortalTypeToPathLink(result.waypoints[firstIdx + 1u].linkType);
            if (result.waypoints[firstIdx + 1u].portalIndex >= 0 && !request.ignore_node_flags) {
                outInfo.return_code = BOT_PATH_TRAVERSAL_PENDING;
            }
        } else {
            goalPos.ToArray(outInfo.second_move_point);
            outInfo.path_link_type = BOT_LINK_WALK;
        }
    } else if (!result.waypoints.empty()) {
        result.waypoints[0].pos.ToArray(outInfo.first_move_point);
        goalPos.ToArray(outInfo.second_move_point);
        outInfo.path_link_type = BOT_LINK_WALK;
    }

    if (request.debug_draw_time > 0.0f && bridge.debug_arrow) {
        const uint32_t col = MakeRgba(255, 220, 40, 220);
        for (size_t i = 0; i + 1 < result.waypoints.size(); ++i) {
            float a[3], b[3];
            (result.waypoints[i].pos + Vec3{0, 0, 12}).ToArray(a);
            (result.waypoints[i + 1].pos + Vec3{0, 0, 12}).ToArray(b);
            bridge.debug_arrow(bridge.user_data, a, b, 6.0f, col, request.debug_draw_time, false);
        }
    }

    return true;
}

void NavQueryEngine::DrawDebugNav(const NavGraph &graph,
                                  const bot_world_bridge_t &bridge,
                                  const Vec3 &viewPos,
                                  float range,
                                  int32_t mode) const {
    if (mode <= 0 || !bridge.debug_line || !graph.Ready()) {
        return;
    }

    const float maxRange = (range > 64.0f) ? range : 768.0f;
    const float maxRangeSq = maxRange * maxRange;
    const float life = 0.06f;

    /* Draw ground polygon outlines (mode >= 1) */
    for (const NavPoly &poly : graph.Ground().polys) {
        if (DistSq(poly.center, viewPos) > maxRangeSq) {
            continue;
        }
        uint32_t col = MakeRgba(40, 220, 255, 190);
        if (poly.flags & kPolyFlagLava)        col = MakeRgba(255, 50, 30, 220);
        else if (poly.flags & kPolyFlagSlime)  col = MakeRgba(80, 255, 60, 220);
        else if (poly.flags & kPolyFlagWater)  col = MakeRgba(40, 120, 255, 220);
        else if (poly.flags & kPolyFlagCrouch) col = MakeRgba(255, 200, 40, 220);
        else if (poly.flags & kPolyFlagRim)    col = MakeRgba(255, 130, 40, 200);

        for (uint8_t i = 0; i < poly.vertCount; ++i) {
            float a[3], b[3];
            (poly.verts[i] + Vec3{0, 0, 4}).ToArray(a);
            (poly.verts[(i + 1) % poly.vertCount] + Vec3{0, 0, 4}).ToArray(b);
            const bool isRim = (poly.rimEdgeMask & (1u << i)) != 0;
            bridge.debug_line(bridge.user_data, a, b,
                              isRim ? MakeRgba(255, 60, 60, 240) : col, life, true);
        }
    }

    /* Draw synthesized off-mesh portals (mode >= 1) */
    if (bridge.debug_arrow) {
        for (const NavPortal &p : graph.Portals()) {
            if (DistSq(p.start, viewPos) > maxRangeSq && DistSq(p.end, viewPos) > maxRangeSq) {
                continue;
            }
            uint32_t col = MakeRgba(255, 255, 255, 220);
            switch (p.type) {
            case PortalType::Teleport:     col = MakeRgba(220, 60, 255, 240); break;
            case PortalType::Plat:         col = MakeRgba(60, 255, 160, 240); break;
            case PortalType::Door:         col = (p.flags & kPortalFlagDisabled)
                                                     ? MakeRgba(255, 40, 40, 240)
                                                     : MakeRgba(255, 220, 60, 240); break;
            case PortalType::Ladder:       col = MakeRgba(255, 160, 40, 240); break;
            case PortalType::Pusher:       col = MakeRgba(40, 255, 255, 240); break;
            case PortalType::WaterExit:
            case PortalType::WaterEntry:   col = MakeRgba(60, 140, 255, 240); break;
            case PortalType::WalkOffLedge: col = MakeRgba(255, 190, 80, 220); break;
            case PortalType::BarrierJump:
            case PortalType::LongJump:     col = MakeRgba(120, 255, 100, 220); break;
            default: break;
            }
            float a[3], b[3];
            (p.start + Vec3{0, 0, 12}).ToArray(a);
            (p.end + Vec3{0, 0, 12}).ToArray(b);
            bridge.debug_arrow(bridge.user_data, a, b, 8.0f, col, life, true);
        }
    }

    /* Draw sparse 3D VolumeNav cells (mode >= 2) */
    if (mode >= 2 && bridge.debug_sphere) {
        for (const NavVolumeCell &cell : graph.Volume().Cells()) {
            if (DistSq(cell.center, viewPos) > maxRangeSq) {
                continue;
            }
            float c[3];
            cell.center.ToArray(c);
            const uint32_t col = (cell.contents & BOT_CONTENTS_WATER)
                                     ? (cell.isSurface ? MakeRgba(80, 220, 255, 200) : MakeRgba(30, 90, 255, 170))
                                     : MakeRgba(180, 180, 255, 110);
            bridge.debug_sphere(bridge.user_data, c, 6.0f, col, life, true);
        }
    }
}

} // namespace fntech2::bot
