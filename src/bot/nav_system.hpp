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
#include "nav_graph.hpp"
#include "nav_query.hpp"
#include "server/bot_api.h"

#include <array>
#include <string>

namespace fntech2::bot {

class NavSystem {
public:
    void OnMapLoad(const std::string &mapName, bool lazyLoad,
                   const bot_world_bridge_t &bridge, bot_nav_stats_t &stats);
    void OnMapUnload();

    bool EnsureReady(NavHull hull, bool forceRebuild,
                     const bot_world_bridge_t &bridge, bot_nav_stats_t &stats);

    void UpdateDynamic(const bot_world_bridge_t &bridge);

    bool GetPathToGoal(const bot_world_bridge_t &bridge,
                       const bot_path_request_t &request,
                       bot_nav_stats_t &stats,
                       bot_path_info_t &outInfo);

    void DrawDebug(const bot_world_bridge_t &bridge, const Vec3 &viewPos,
                   float range, int32_t mode) const;

    const NavGraph &Graph(NavHull hull = NavHull::Player) const {
        return graphs_[static_cast<size_t>(hull)];
    }
    NavGraph &Graph(NavHull hull = NavHull::Player) {
        return graphs_[static_cast<size_t>(hull)];
    }
    NavQueryEngine &Query() { return query_; }
    const NavQueryEngine &Query() const { return query_; }

    bool IsReady(NavHull hull = NavHull::Player) const {
        return graphs_[static_cast<size_t>(hull)].Ready();
    }

private:
    bool BuildOrLoadHull(NavHull hull, bool forceRebuild,
                         const bot_world_bridge_t &bridge, bot_nav_stats_t &stats);
    bool EnsureGeometryHash(const bot_world_bridge_t &bridge);
    bool EnsureBspExtracted(const bot_world_bridge_t &bridge);
    std::string CachePathFor(NavHull hull, uint64_t hash) const;

    std::string mapName_;
    bool geometryHashValid_ = false;
    uint64_t geometryHash_ = 0;
    bool bspExtracted_ = false;
    bool bspAttempted_ = false;
    ExtractedBspGeometry bspGeom_;

    std::array<NavGraph, static_cast<size_t>(NavHull::Count)> graphs_{};
    std::array<bool, static_cast<size_t>(NavHull::Count)> buildAttempted_{};
    NavQueryEngine query_;
    uint32_t dynamicTickCounter_ = 0;
};

} // namespace fntech2::bot
