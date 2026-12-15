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

#include "nav_system.hpp"
#include "bot_profiler.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace fntech2::bot {

namespace {

std::string SanitizeMapName(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    for (char ch : in) {
        if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-') {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        } else {
            out.push_back('_');
        }
    }
    return out.empty() ? std::string("map") : out;
}

uint64_t ClockUs(const bot_world_bridge_t &bridge) {
    return bridge.microseconds ? bridge.microseconds(bridge.user_data) : DefaultSteadyMicroseconds();
}

} // namespace

void NavSystem::OnMapUnload() {
    mapName_.clear();
    geometryHashValid_ = false;
    geometryHash_ = 0;
    bspExtracted_ = false;
    bspAttempted_ = false;
    bspGeom_ = {};
    for (auto &g : graphs_) {
        g.Clear();
    }
    buildAttempted_.fill(false);
    dynamicTickCounter_ = 0;
}

void NavSystem::OnMapLoad(const std::string &mapName, bool lazyLoad,
                          const bot_world_bridge_t &bridge, bot_nav_stats_t &stats) {
    OnMapUnload();
    mapName_ = mapName;
    if (!lazyLoad && !mapName_.empty()) {
        EnsureReady(NavHull::Player, false, bridge, stats);
    }
}

std::string NavSystem::CachePathFor(NavHull hull, uint64_t hash) const {
    char buf[160];
    const std::string safeMap = SanitizeMapName(mapName_);
    std::snprintf(buf, sizeof(buf), "navcache/%s_h%u_%016llx.fnnav",
                  safeMap.c_str(),
                  static_cast<unsigned>(hull),
                  static_cast<unsigned long long>(hash));
    return std::string(buf);
}

bool NavSystem::EnsureGeometryHash(const bot_world_bridge_t &bridge) {
    if (geometryHashValid_) {
        return true;
    }
    if (bspExtracted_) {
        geometryHash_ = bspGeom_.geometryHash;
        geometryHashValid_ = true;
        return true;
    }
    if (!bridge.get_bsp_world) {
        return false;
    }
    bot_bsp_world_view_t view{};
    if (!bridge.get_bsp_world(bridge.user_data, &view)) {
        return false;
    }
    const uint64_t h = ComputeBspGeometryHash(view);
    if (bridge.release_bsp_world) {
        bridge.release_bsp_world(bridge.user_data, &view);
    }
    if (h == 0ULL) {
        return false;
    }
    geometryHash_ = h;
    geometryHashValid_ = true;
    return true;
}

bool NavSystem::EnsureBspExtracted(const bot_world_bridge_t &bridge) {
    if (bspExtracted_) {
        return true;
    }
    if (bspAttempted_) {
        return false;
    }
    bspAttempted_ = true;

    if (!bridge.get_bsp_world) {
        return false;
    }

    bot_bsp_world_view_t view{};
    if (!bridge.get_bsp_world(bridge.user_data, &view)) {
        return false;
    }

    bspExtracted_ = ExtractBspCollisionGeometry(view, bspGeom_);

    if (bridge.release_bsp_world) {
        bridge.release_bsp_world(bridge.user_data, &view);
    }
    return bspExtracted_;
}

bool NavSystem::BuildOrLoadHull(NavHull hull, bool forceRebuild,
                                const bot_world_bridge_t &bridge, bot_nav_stats_t &stats) {
    const size_t idx = static_cast<size_t>(hull);
    if (!forceRebuild && graphs_[idx].Ready()) {
        return true;
    }
    if (!forceRebuild && buildAttempted_[idx]) {
        return false;
    }
    buildAttempted_[idx] = true;

    const uint64_t t0 = ClockUs(bridge);

    if (!EnsureGeometryHash(bridge)) {
        return false;
    }

    const std::string cachePath = CachePathFor(hull, geometryHash_);
    bool loadedFromCache = false;

    if (!forceRebuild && bridge.read_cache_file) {
        size_t sz = 0;
        void *buf = bridge.read_cache_file(bridge.user_data, cachePath.c_str(), &sz);
        if (buf) {
            if (sz > 0 && graphs_[idx].LoadFromBytes(static_cast<const uint8_t *>(buf), sz, geometryHash_)) {
                loadedFromCache = true;
            }
            if (bridge.free_fs_file) {
                bridge.free_fs_file(bridge.user_data, buf);
            }
        }
    }

    if (!loadedFromCache) {
        if (!EnsureBspExtracted(bridge)) {
            return false;
        }
        if (!graphs_[idx].Build(bspGeom_, bridge, hull)) {
            return false;
        }
        if (bridge.write_cache_file) {
            std::vector<uint8_t> compressed;
            if (graphs_[idx].SaveToBytes(compressed)) {
                bridge.write_cache_file(bridge.user_data, cachePath.c_str(),
                                        compressed.data(), compressed.size());
            }
        }
    }

    graphs_[idx].BindLiveEntities(bridge);
    graphs_[idx].UpdateDynamicPortals(bridge);
    query_.ReserveForGraph(graphs_[idx]);

    const uint64_t t1 = ClockUs(bridge);
    const float buildMs = static_cast<float>((t1 >= t0) ? (t1 - t0) : 0ULL) * 0.001f;

    if (hull == NavHull::Player) {
        stats.nav_ready = graphs_[idx].Ready();
        stats.nav_cache_hit = loadedFromCache;
        stats.nav_build_ms = buildMs;
        stats.nav_ground_polys = static_cast<uint32_t>(graphs_[idx].GroundNodeCount());
        stats.nav_portals = static_cast<uint32_t>(graphs_[idx].Portals().size());
        stats.nav_volume_cells = static_cast<uint32_t>(graphs_[idx].VolumeNodeCount());
        stats.nav_wcc_count = graphs_[idx].WccCount();
        stats.nav_scc_count = graphs_[idx].SccCount();
    }

    if (bridge.log_print) {
        char msg[256];
        std::snprintf(msg, sizeof(msg),
                      "Nav [%s hull=%u]: %s in %.2fms (%d polys, %zu portals, %d vol cells, %u wcc, %u scc)\n",
                      mapName_.c_str(),
                      static_cast<unsigned>(hull),
                      loadedFromCache ? "cache hit" : "built",
                      buildMs,
                      graphs_[idx].GroundNodeCount(),
                      graphs_[idx].Portals().size(),
                      graphs_[idx].VolumeNodeCount(),
                      graphs_[idx].WccCount(),
                      graphs_[idx].SccCount());
        bridge.log_print(bridge.user_data, 1, msg);
    }

    return graphs_[idx].Ready();
}

bool NavSystem::EnsureReady(NavHull hull, bool forceRebuild,
                            const bot_world_bridge_t &bridge, bot_nav_stats_t &stats) {
    if (forceRebuild) {
        buildAttempted_[static_cast<size_t>(hull)] = false;
        if (!bspExtracted_) {
            bspAttempted_ = false;
        }
    }
    return BuildOrLoadHull(hull, forceRebuild, bridge, stats);
}

void NavSystem::UpdateDynamic(const bot_world_bridge_t &bridge) {
    ++dynamicTickCounter_;
    /* Refresh dynamic door/plat states at ~4Hz (every 10 ticks at 40Hz) */
    if ((dynamicTickCounter_ % 10u) != 1u) {
        return;
    }
    for (auto &g : graphs_) {
        if (g.Ready()) {
            g.UpdateDynamicPortals(bridge);
        }
    }
}

bool NavSystem::GetPathToGoal(const bot_world_bridge_t &bridge,
                              const bot_path_request_t &request,
                              bot_nav_stats_t &stats,
                              bot_path_info_t &outInfo) {
    if (!request.ignore_node_flags &&
        (request.path_flags & (BOT_PFLAG_WALK | BOT_PFLAG_WATER)) == 0) {
        std::memset(&outInfo, 0, sizeof(outInfo));
        outInfo.return_code = BOT_PATH_MISSING_WALK_OR_SWIM_FLAG;
        return false;
    }

    const NavHull hull = SelectHullForSize(request.hull_radius, request.hull_height);
    if (!EnsureReady(hull, false, bridge, stats)) {
        /* Fallback to Player hull if larger monster hull had no walkable spans */
        if (hull == NavHull::Player || !EnsureReady(NavHull::Player, false, bridge, stats)) {
            std::memset(&outInfo, 0, sizeof(outInfo));
            outInfo.return_code = BOT_PATH_NO_NAV_AVAILABLE;
            return false;
        }
        return query_.ExecuteGetPathToGoal(graphs_[static_cast<size_t>(NavHull::Player)],
                                           bridge, request, &stats, outInfo);
    }

    return query_.ExecuteGetPathToGoal(graphs_[static_cast<size_t>(hull)],
                                       bridge, request, &stats, outInfo);
}

void NavSystem::DrawDebug(const bot_world_bridge_t &bridge, const Vec3 &viewPos,
                          float range, int32_t mode) const {
    if (mode <= 0) {
        return;
    }
    const NavGraph &g = graphs_[static_cast<size_t>(NavHull::Player)];
    if (g.Ready()) {
        query_.DrawDebugNav(g, bridge, viewPos, range, mode);
    }
}

} // namespace fntech2::bot
