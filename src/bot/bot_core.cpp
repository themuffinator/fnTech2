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

#include "bot_core.hpp"

#include <cstdio>
#include <cstring>
#include <new>

namespace fntech2::bot {

BotCore::BotCore(const bot_world_bridge_t &bridge) : bridge_(bridge) {
    config_.enable = true;
    config_.nav_lazy = true;
    config_.nav_debug = 0;
    config_.nav_debug_range = 768.0f;
    config_.bot_debug = 0;
    config_.skill = 3.0f;
    config_.skill_variance = 0.35f;
    config_.min_clients = 0;
    config_.chat_enable = true;
    config_.chat_delay_scale = 1.0f;
    config_.think_budget_us = 2000;
    config_.los_budget_per_frame = 24;
    config_.search_budget_per_frame = 4;
}

BotCore::~BotCore() {
    OnMapUnload();
}

uint64_t BotCore::NowUs() const {
    if (bridge_.microseconds) {
        return bridge_.microseconds(bridge_.user_data);
    }
    return DefaultSteadyMicroseconds();
}

void BotCore::UpdateConfig(const bot_config_t &cfg) {
    config_ = cfg;
}

void BotCore::OnMapLoad(const char *mapName) {
    /* Note: SV_Bot_UnloadMap() runs before SpawnEntities(), so edicts registered
     * during SpawnEntities() are already in registry_ and must be preserved. */
    profiler_.Nav() = {};
    mapName_ = mapName ? mapName : "";
    mapLoaded_ = !mapName_.empty();
    if (mapLoaded_) {
        /* Never eagerly build navmesh when bots are disabled (bot_enable 0) */
        const bool effectiveLazy = config_.nav_lazy || !config_.enable;
        nav_.OnMapLoad(mapName_, effectiveLazy, bridge_, profiler_.Nav());
        manager_.OnMapLoad(bridge_, config_);
    }
}

void BotCore::OnMapUnload() {
    manager_.OnMapUnload();
    nav_.OnMapUnload();
    registry_.Clear();
    mapName_.clear();
    mapLoaded_ = false;
    profiler_.Nav() = {};
}

void BotCore::OnClientDisconnect(int32_t clientNum) {
    manager_.OnClientDisconnect(clientNum);
}

void BotCore::PreFrame() {
    if (!config_.enable || !mapLoaded_) {
        return;
    }
    const uint64_t t0 = NowUs();

    if (manager_.ActiveCount() > 0 || config_.min_clients > 0) {
        nav_.UpdateDynamic(bridge_);
        manager_.PreFrame(bridge_, config_, registry_, nav_, profiler_.Nav());
    }

    if (config_.nav_debug > 0) {
        if (!nav_.IsReady(NavHull::Player)) {
            nav_.EnsureReady(NavHull::Player, false, bridge_, profiler_.Nav());
        }
        /* Draw around first active client if present */
        Vec3 viewPos{};
        if (bridge_.read_entity) {
            bot_entity_snapshot_t snap{};
            if (bridge_.read_entity(bridge_.user_data, 1, &snap) && snap.inuse) {
                viewPos = Vec3{snap.origin};
            }
        }
        nav_.DrawDebug(bridge_, viewPos, config_.nav_debug_range, config_.nav_debug);
    }

    const uint64_t t1 = NowUs();
    const uint64_t elapsed = (t1 >= t0) ? (t1 - t0) : 0ULL;
    profiler_.RecordFrameUs(static_cast<uint32_t>(
        elapsed > 0xFFFFFFFFULL ? 0xFFFFFFFFULL : elapsed));
}

void BotCore::PostFrame() {
    if (!config_.enable || !mapLoaded_) {
        return;
    }
}

void BotCore::OnSound(const bot_sound_event_t &ev) {
    if (!config_.enable || !mapLoaded_) {
        return;
    }
    manager_.OnSound(ev, manager_.CurrentSimTime());
}

void BotCore::OnChatHeard(int32_t senderClient, bool teamOnly, const char *text) {
    if (!config_.enable || !mapLoaded_) {
        return;
    }
    manager_.OnChatHeard(senderClient, teamOnly, text, manager_.CurrentSimTime(), config_);
}

void BotCore::RegisterEdict(int32_t entnum) {
    if (entnum < 0 || entnum >= BOT_MAX_EDICTS) {
        return;
    }
    uint32_t categories = BOT_ENTCAT_NONE;
    if (bridge_.read_entity) {
        bot_entity_snapshot_t snap{};
        if (bridge_.read_entity(bridge_.user_data, entnum, &snap) && snap.inuse) {
            categories = snap.categories;
        }
    }
    registry_.Register(entnum, categories);
}

void BotCore::UnRegisterEdict(int32_t entnum) {
    registry_.Unregister(entnum);
}

bot_goal_return_t BotCore::MoveToPoint(int32_t botEntnum, const Vec3 &point, float moveTolerance) {
    if (!mapLoaded_) {
        return BOT_GOAL_ERROR;
    }
    return manager_.MoveToPoint(botEntnum, point, moveTolerance);
}

bot_goal_return_t BotCore::FollowActor(int32_t botEntnum, int32_t actorEntnum) {
    if (!mapLoaded_) {
        return BOT_GOAL_ERROR;
    }
    return manager_.FollowActor(botEntnum, actorEntnum);
}

bool BotCore::GetPathToGoal(const bot_path_request_t &request, bot_path_info_t &info) {
    if (!request.ignore_node_flags &&
        (request.path_flags & (BOT_PFLAG_WALK | BOT_PFLAG_WATER)) == 0) {
        std::memset(&info, 0, sizeof(info));
        info.return_code = BOT_PATH_MISSING_WALK_OR_SWIM_FLAG;
        return false;
    }
    if (!mapLoaded_) {
        std::memset(&info, 0, sizeof(info));
        info.return_code = BOT_PATH_NO_NAV_AVAILABLE;
        return false;
    }
    return nav_.GetPathToGoal(bridge_, request, profiler_.Nav(), info);
}

int32_t BotCore::AddBot(const char *nameOrChar, float skillOverride,
                        int32_t teamOverride, const char *styleOverride) {
    if (!config_.enable || !mapLoaded_) {
        return -1;
    }
    return manager_.AddBot(bridge_, config_, nav_, profiler_.Nav(),
                           nameOrChar, skillOverride, teamOverride, styleOverride);
}

bool BotCore::RemoveBot(const char *nameOrSlot) {
    return manager_.RemoveBot(bridge_, nameOrSlot);
}

int32_t BotCore::KickAllBots() {
    return manager_.KickAllBots(bridge_);
}

bool BotCore::BuildNav(bool forceRebuild) {
    if (!mapLoaded_) {
        return false;
    }
    return nav_.EnsureReady(NavHull::Player, forceRebuild, bridge_, profiler_.Nav());
}

void BotCore::GetProfileStats(bot_profile_stats_t &outStats) const {
    profiler_.Export(outStats, manager_.ActiveCount(), registry_.Count());
}

void BotCore::ResetProfileStats() {
    profiler_.ResetSamples();
}

uint32_t BotCore::FormatStatus(char *buf, size_t bufSize) const {
    return manager_.FormatStatus(buf, bufSize,
                                 mapLoaded_ ? mapName_.c_str() : "",
                                 registry_.Count(),
                                 profiler_.Nav().nav_ready);
}

uint32_t BotCore::FormatNavInfo(char *buf, size_t bufSize) const {
    if (!buf || bufSize == 0) {
        return 0;
    }
    const bot_nav_stats_t &ns = profiler_.Nav();
    const int n = std::snprintf(
        buf, bufSize,
        "Nav (%s): ready=%s cache=%s build=%.2fms polys=%u portals=%u vol_cells=%u wcc=%u scc=%u\n"
        "Queries: searches=%llu quick_rejects=%llu nodes_expanded=%llu fields=%llu ticks=%llu\n",
        mapLoaded_ ? mapName_.c_str() : "<none>",
        ns.nav_ready ? "yes" : "no",
        ns.nav_cache_hit ? "hit" : "build",
        ns.nav_build_ms,
        ns.nav_ground_polys,
        ns.nav_portals,
        ns.nav_volume_cells,
        ns.nav_wcc_count,
        ns.nav_scc_count,
        static_cast<unsigned long long>(ns.path_searches),
        static_cast<unsigned long long>(ns.quick_rejects),
        static_cast<unsigned long long>(ns.nodes_expanded),
        static_cast<unsigned long long>(ns.field_searches),
        static_cast<unsigned long long>(ns.search_ticks));
    return (n > 0) ? static_cast<uint32_t>(n) : 0u;
}

} // namespace fntech2::bot

/* ======================== C ABI exports ======================== */

struct bot_core_s {
    fntech2::bot::BotCore impl;
    explicit bot_core_s(const bot_world_bridge_t &bridge) : impl(bridge) {}
};

extern "C" {

bot_core_t *BotCore_Create(const bot_world_bridge_t *bridge) {
    if (!bridge) {
        return nullptr;
    }
    return new (std::nothrow) bot_core_s(*bridge);
}

void BotCore_Destroy(bot_core_t *core) {
    delete core;
}

void BotCore_UpdateConfig(bot_core_t *core, const bot_config_t *cfg) {
    if (core && cfg) {
        core->impl.UpdateConfig(*cfg);
    }
}

void BotCore_OnMapLoad(bot_core_t *core, const char *map_name) {
    if (core) {
        core->impl.OnMapLoad(map_name);
    }
}

void BotCore_OnMapUnload(bot_core_t *core) {
    if (core) {
        core->impl.OnMapUnload();
    }
}

void BotCore_OnClientDisconnect(bot_core_t *core, int32_t client_num) {
    if (core) {
        core->impl.OnClientDisconnect(client_num);
    }
}

void BotCore_PreFrame(bot_core_t *core) {
    if (core) {
        core->impl.PreFrame();
    }
}

void BotCore_PostFrame(bot_core_t *core) {
    if (core) {
        core->impl.PostFrame();
    }
}

void BotCore_OnSound(bot_core_t *core, const bot_sound_event_t *ev) {
    if (core && ev) {
        core->impl.OnSound(*ev);
    }
}

void BotCore_OnChatHeard(bot_core_t *core, int32_t sender_client, bool team_only, const char *text) {
    if (core) {
        core->impl.OnChatHeard(sender_client, team_only, text);
    }
}

void BotCore_RegisterEdict(bot_core_t *core, int32_t entnum) {
    if (core) {
        core->impl.RegisterEdict(entnum);
    }
}

void BotCore_UnRegisterEdict(bot_core_t *core, int32_t entnum) {
    if (core) {
        core->impl.UnRegisterEdict(entnum);
    }
}

bot_goal_return_t BotCore_MoveToPoint(bot_core_t *core, int32_t bot_entnum,
                                      const float point[3], float move_tolerance) {
    if (!core || !point) {
        return BOT_GOAL_ERROR;
    }
    return core->impl.MoveToPoint(bot_entnum, fntech2::bot::Vec3{point}, move_tolerance);
}

bot_goal_return_t BotCore_FollowActor(bot_core_t *core, int32_t bot_entnum, int32_t actor_entnum) {
    if (!core) {
        return BOT_GOAL_ERROR;
    }
    return core->impl.FollowActor(bot_entnum, actor_entnum);
}

bool BotCore_GetPathToGoal(bot_core_t *core, const bot_path_request_t *request, bot_path_info_t *info) {
    if (!core || !request || !info) {
        if (info) {
            std::memset(info, 0, sizeof(*info));
            info->return_code = BOT_PATH_NO_NAV_AVAILABLE;
        }
        return false;
    }
    return core->impl.GetPathToGoal(*request, *info);
}

int32_t BotCore_AddBot(bot_core_t *core, const char *name_or_char,
                       float skill_override, int32_t team_override,
                       const char *style_override) {
    return core ? core->impl.AddBot(name_or_char, skill_override, team_override, style_override) : -1;
}

bool BotCore_RemoveBot(bot_core_t *core, const char *name_or_slot) {
    return core ? core->impl.RemoveBot(name_or_slot) : false;
}

int32_t BotCore_KickAllBots(bot_core_t *core) {
    return core ? core->impl.KickAllBots() : 0;
}

bool BotCore_BuildNav(bot_core_t *core, bool force_rebuild) {
    return core ? core->impl.BuildNav(force_rebuild) : false;
}

void BotCore_GetProfileStats(const bot_core_t *core, bot_profile_stats_t *out_stats) {
    if (core && out_stats) {
        core->impl.GetProfileStats(*out_stats);
    }
}

void BotCore_ResetProfileStats(bot_core_t *core) {
    if (core) {
        core->impl.ResetProfileStats();
    }
}

uint32_t BotCore_FormatStatus(const bot_core_t *core, char *buf, size_t buf_size) {
    return core ? core->impl.FormatStatus(buf, buf_size) : 0u;
}

uint32_t BotCore_FormatNavInfo(const bot_core_t *core, char *buf, size_t buf_size) {
    return core ? core->impl.FormatNavInfo(buf, buf_size) : 0u;
}

} // extern "C"
