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

#include "nav_graph.hpp"
#include "nav_types.hpp"

#include <cstdint>
#include <vector>

namespace fntech2::bot {

struct NavQueryFilter {
    uint32_t    pathFlags = BOT_PFLAG_WALK | BOT_PFLAG_WALK_OFF_LEDGE |
                            BOT_PFLAG_LONG_JUMP | BOT_PFLAG_BARRIER_JUMP |
                            BOT_PFLAG_ELEVATOR | BOT_PFLAG_WATER;
    bool        ignoreNodeFlags = false;
    float       maxDropHeight = 0.0f; /* 0 = unlimited if WalkOffLedge enabled */
    float       maxJumpHeight = 0.0f; /* 0 = unlimited if BarrierJump enabled */
    bool        allowStrafeJump = false;
    bool        avoidHazards = true;
};

/*
 * Zero-per-query-allocation search pool & path query engine:
 *   - Monotonic stamp clearing (O(1) reset between searches)
 *   - Binary min-heap A* with WCC/SCC O(1) directed quick-reject
 *   - Single-source Dijkstra cost field with branch-and-bound early exit
 *     (evaluates all candidate items/objectives in ONE search: weight / (routeCost + extra))
 *   - Safe collision-verified string-pulling (never cuts across pits > step height,
 *     pain/lava/slime floors, unclimbed risers, overhangs, or transport portals)
 */
class NavQueryEngine {
public:
    void ReserveForGraph(const NavGraph &graph);

    /* Point-to-point A* path + safe collision-verified string-pulling */
    bool FindPath(const NavGraph &graph,
                  const bot_world_bridge_t &bridge,
                  const Vec3 &startPos,
                  const Vec3 &goalPos,
                  const NavQueryFilter &filter,
                  float searchRadius,
                  float minHeight,
                  float maxHeight,
                  float arriveDist,
                  bot_nav_stats_t *stats,
                  NavPathResult &outResult);

    /*
     * Single-source Dijkstra cost field with branch-and-bound early exit:
     * prices all candidate nodes in ONE search via score = weight / (routeCost + extraCost).
     */
    bool SelectBestCandidate(const NavGraph &graph,
                             int32_t startNode,
                             const NavQueryFilter &filter,
                             const NavCostCandidate *candidates,
                             size_t candidateCount,
                             float maxSearchCost,
                             bot_nav_stats_t *stats,
                             NavCandidateResult &outBest);

    /* Reconstruct waypoint corridor from the most recent SelectBestCandidate() Dijkstra tree */
    bool ReconstructLastCandidatePath(const NavGraph &graph,
                                      const bot_world_bridge_t &bridge,
                                      const Vec3 &startPos,
                                      int32_t startNode,
                                      const Vec3 &goalPos,
                                      int32_t goalNode,
                                      const NavQueryFilter &filter,
                                      NavPathResult &outResult);

    /* Bounded single-source cost field (reads costs directly via LastRouteCost(node)) */
    void BuildCostField(const NavGraph &graph,
                        int32_t startNode,
                        const NavQueryFilter &filter,
                        float maxSearchCost,
                        bot_nav_stats_t *stats);

    float LastRouteCost(int32_t node) const;

    /* Safe string-pulling over a raw corridor waypoint sequence */
    void SafeStringPull(const bot_world_bridge_t &bridge,
                        const NavGraph &graph,
                        std::vector<NavWaypoint> &waypoints) const;

    /* Adapter implementing the public GetPathToGoal ABI */
    bool ExecuteGetPathToGoal(const NavGraph &graph,
                              const bot_world_bridge_t &bridge,
                              const bot_path_request_t &request,
                              bot_nav_stats_t *stats,
                              bot_path_info_t &outInfo);

    /* 3D debug visualization using engine R_AddDebug* bridge callbacks */
    void DrawDebugNav(const NavGraph &graph,
                      const bot_world_bridge_t &bridge,
                      const Vec3 &viewPos,
                      float range,
                      int32_t mode) const;

private:
    struct HeapItem {
        float   fScore;
        int32_t node;
    };

    void NextStamp(int32_t nodeCount);
    void HeapPush(float fScore, int32_t node);
    HeapItem HeapPop();

    bool IsPortalPassable(const NavPortal &portal, const NavQueryFilter &filter) const;
    bool IsNodePassable(const NavGraph &graph, int32_t node, const NavQueryFilter &filter) const;
    bool IsShortcutSafe(const bot_world_bridge_t &bridge,
                        const Vec3 &fromGround,
                        const Vec3 &toGround,
                        float sampleSpacing = 24.0f) const;

    /* Preallocated search workspace — zero heap allocations during queries */
    std::vector<uint32_t>   visitedStamp_;
    std::vector<uint32_t>   closedStamp_;
    std::vector<float>      gScore_;
    std::vector<int32_t>    cameFrom_;
    std::vector<int32_t>    cameViaPortal_;
    std::vector<int32_t>    candidateAtNode_;
    std::vector<uint32_t>   candidateStamp_;
    std::vector<HeapItem>   openHeap_;
    std::vector<int32_t>    scratchNodeChain_;
    std::vector<int32_t>    scratchPortalChain_;
    NavPathResult           monsterPathScratch_;
    uint32_t                curStamp_ = 0;
    uint32_t                curCandStamp_ = 0;
};

} // namespace fntech2::bot
