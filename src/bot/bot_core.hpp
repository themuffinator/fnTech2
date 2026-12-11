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

#include "bot_handles.hpp"
#include "bot_manager.hpp"
#include "bot_math.hpp"
#include "bot_profiler.hpp"
#include "nav_system.hpp"
#include "server/bot_api.h"

#include <string>

namespace fntech2::bot {

class BotCore {
public:
    explicit BotCore(const bot_world_bridge_t &bridge);
    ~BotCore();

    void UpdateConfig(const bot_config_t &cfg);
    void OnMapLoad(const char *mapName);
    void OnMapUnload();
    void OnClientDisconnect(int32_t clientNum);

    void PreFrame();
    void PostFrame();
    void OnSound(const bot_sound_event_t &ev);
    void OnChatHeard(int32_t senderClient, bool teamOnly, const char *text);

    void RegisterEdict(int32_t entnum);
    void UnRegisterEdict(int32_t entnum);
    bot_goal_return_t MoveToPoint(int32_t botEntnum, const Vec3 &point, float moveTolerance);
    bot_goal_return_t FollowActor(int32_t botEntnum, int32_t actorEntnum);
    bool GetPathToGoal(const bot_path_request_t &request, bot_path_info_t &info);

    int32_t AddBot(const char *nameOrChar, float skillOverride,
                   int32_t teamOverride, const char *styleOverride);
    bool RemoveBot(const char *nameOrSlot);
    int32_t KickAllBots();
    bool BuildNav(bool forceRebuild);

    void GetProfileStats(bot_profile_stats_t &outStats) const;
    void ResetProfileStats();
    uint32_t FormatStatus(char *buf, size_t bufSize) const;
    uint32_t FormatNavInfo(char *buf, size_t bufSize) const;

    const bot_world_bridge_t &Bridge() const { return bridge_; }
    const bot_config_t &Config() const { return config_; }
    const EdictRegistry &Registry() const { return registry_; }
    BotProfiler &Profiler() { return profiler_; }
    NavSystem &Nav() { return nav_; }
    const NavSystem &Nav() const { return nav_; }

private:
    uint64_t NowUs() const;

    bot_world_bridge_t bridge_{};
    bot_config_t config_{};
    EdictRegistry registry_{};
    BotProfiler profiler_{};
    NavSystem nav_{};
    BotManager manager_{};
    std::string mapName_;
    bool mapLoaded_ = false;
};

} // namespace fntech2::bot
