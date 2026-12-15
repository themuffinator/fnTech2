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

#include "bot_aim.hpp"
#include "bot_chat.hpp"
#include "bot_combat.hpp"
#include "bot_movement.hpp"
#include "bot_objective.hpp"
#include "bot_perception.hpp"
#include "bot_state.hpp"
#include "bot_tactics.hpp"
#include "bot_traits.hpp"
#include "bot_weapons.hpp"
#include "nav_system.hpp"

#include <array>
#include <cstdint>

namespace fntech2::bot {

/*
 * Top-level BotManager orchestrating up to kMaxActiveBots real-client-slot bots:
 *   - Fixed contiguous BotAgent pool (zero per-frame heap allocations)
 *   - Shared once-per-frame EntityFrameCache
 *   - Demand-aware LOS, path-search, and wall-clock frame budgeting
 *   - bot_minClients auto-fill management
 *   - Game-DLL scripted orders (Bot_MoveToPoint / Bot_FollowActor)
 *   - 3D debug overlay (bot_debug 1..3)
 */
class BotManager {
public:
    BotManager();

    void OnMapLoad(const bot_world_bridge_t &bridge, const bot_config_t &cfg);
    void OnMapUnload();
    void OnClientDisconnect(int32_t clientNum);

    void PreFrame(const bot_world_bridge_t &bridge,
                  const bot_config_t &cfg,
                  const EdictRegistry &registry,
                  NavSystem &nav,
                  bot_nav_stats_t &stats);

    void OnSound(const bot_sound_event_t &ev, float now);
    void OnChatHeard(int32_t senderClient, bool teamOnly, const char *text,
                     float now, const bot_config_t &cfg);

    bot_goal_return_t MoveToPoint(int32_t botEntnum, const Vec3 &point, float moveTolerance);
    bot_goal_return_t FollowActor(int32_t botEntnum, int32_t actorEntnum);

    int32_t AddBot(const bot_world_bridge_t &bridge,
                   const bot_config_t &cfg,
                   NavSystem &nav,
                   bot_nav_stats_t &stats,
                   const char *nameOrChar,
                   float skillOverride,
                   int32_t teamOverride,
                   const char *styleOverride);

    bool RemoveBot(const bot_world_bridge_t &bridge, const char *nameOrSlot);
    int32_t KickAllBots(const bot_world_bridge_t &bridge);

    uint32_t ActiveCount() const { return activeCount_; }
    float CurrentSimTime() const { return simTime_; }

    uint32_t FormatStatus(char *buf, size_t bufSize,
                          const char *mapName, uint32_t registeredEdicts,
                          bool navReady) const;

    const TraitDatabase &TraitsDb() const { return traitsDb_; }
    const WeaponCatalog &Weapons() const { return weapons_; }

private:
    void EnsureFsAssetsLoaded(const bot_world_bridge_t &bridge);
    BotAgent *FindBotByClient(int32_t clientNum);
    BotAgent *FindBotByEnt(int32_t entnum);
    const BotAgent *FindBotByEnt(int32_t entnum) const;

    void MaintainMinClients(const bot_world_bridge_t &bridge,
                            const bot_config_t &cfg,
                            const bot_gamemode_info_t &mode,
                            NavSystem &nav,
                            bot_nav_stats_t &stats);

    void TickSingleBot(BotAgent &bot,
                       const bot_world_bridge_t &bridge,
                       const bot_config_t &cfg,
                       const bot_gamemode_info_t &mode,
                       NavSystem &nav,
                       const BotObjective::TeamRoleAssignment *roleAssign,
                       float dt,
                       float now,
                       int32_t &losBudget,
                       int32_t &searchBudget,
                       bot_nav_stats_t &stats);

    void DrawBotDebug(const BotAgent &bot, const bot_world_bridge_t &bridge, int32_t mode) const;

    std::array<BotAgent, kMaxActiveBots> bots_{};
    uint32_t activeCount_ = 0;
    uint32_t botThinkCursor_ = 0;
    uint32_t spawnSeedCounter_ = 1;
    float simTime_ = 0.0f;
    float nextMinClientCheck_ = 0.0f;
    bool fsAssetsLoaded_ = false;

    WeaponCatalog weapons_{};
    TraitDatabase traitsDb_{};
    ChatEngine chat_{};
    VisRowCache visCache_{};
    BotSoundRing soundRing_{};
    EntityFrameCache entityCache_{};
    PortalReservationTable reservations_{};
    ItemRespawnTracker itemTracker_{};
    BotObjective::FlagInfo redFlag_{};
    BotObjective::FlagInfo blueFlag_{};

    /* Fixed scratch arrays for zero-alloc per-frame team role computation */
    std::array<BotObjective::TeamBotDesc, kMaxActiveBots> teamDescs_{};
    std::array<BotObjective::TeamRoleAssignment, kMaxActiveBots> teamAssigns_{};
    std::array<int32_t, kMaxActiveBots> assignIdxBySlot_{};
};

} // namespace fntech2::bot
