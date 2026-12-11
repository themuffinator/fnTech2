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

#include "bot_objective.hpp"
#include "bot_state.hpp"
#include "nav_graph.hpp"
#include "nav_query.hpp"

namespace fntech2::bot {

/*
 * Clean Utility Tactical Planner (no bloated behavior tree):
 *   Priority cascade:
 *     1. Emergency survival (escape lava/slime, surface when drowning)
 *     2. Scripted game-API orders (Bot_MoveToPoint / Bot_FollowActor)
 *     3. Danger evasion
 *     4. Assigned BotObjective team role (CTF / Freeze Tag / Horde / Co-op)
 *     5. Combat positioning / CombatAdvantage() retreat toward health while fighting
 *     6. Item control via ONE single-source Dijkstra cost field with branch-and-bound
 *        early exit + witnessed major-item respawn timing + teammate deconfliction
 *     7. Novelty-weighted roaming
 */
void UpdateBotTactics(BotAgent &bot,
                      const NavGraph &graph,
                      NavQueryEngine &query,
                      const bot_world_bridge_t &bridge,
                      const EntityFrameCache &cache,
                      const WeaponCatalog &weapons,
                      const bot_gamemode_info_t &mode,
                      const BotObjective::TeamRoleAssignment *roleAssign,
                      ItemRespawnTracker &itemTracker,
                      float now,
                      int32_t &searchBudgetRemaining,
                      bot_nav_stats_t *stats);

/* Score a pickup item's intrinsic weight for a bot (exposed for unit tests) */
float ScoreItemDesire(const bot_entity_snapshot_t &botSnap,
                      const bot_entity_snapshot_t &item,
                      const BotTraits &traits,
                      const WeaponCatalog &weapons,
                      const bot_gamemode_info_t &mode,
                      float secondsUntilRespawn);

} // namespace fntech2::bot
