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

#include "bot_state.hpp"

#include <array>
#include <cstdint>

namespace fntech2::bot::BotObjective {

struct FlagInfo {
    bool    present = false;
    bool    atBase = true;
    bool    dropped = false;
    bool    carried = false;
    int32_t entnum = -1;
    int32_t carrierEnt = -1;
    Vec3    pos{};
    Vec3    homePos{};
};

struct TeamBotDesc {
    int32_t     botSlot = -1;
    int32_t     entnum = -1;
    int32_t     team = 0;
    Vec3        origin{};
    bool        alive = false;
    bool        carryingFlag = false;
    bool        frozen = false;
    float       objectiveFocus = 0.75f;
};

struct TeamRoleAssignment {
    int32_t     botSlot = -1;
    BotTeamRole role = BotTeamRole::Free;
    Vec3        targetPos{};
    int32_t     targetEnt = -1;
};

/*
 * Stateless deterministic team-role allocator:
 *   - CTF: CaptureFlag (carrier), ReturnFlag (dropped home flag), InterceptCarrier
 *     (enemy carrying our flag), EscortCarrier (1-2 escorts), AttackFlag (1-2 attackers),
 *     DefendFlag (1 defender); surplus bots remain BotTeamRole::Free to control powerups/roam.
 *   - Freeze Tag: assigns closest unfrozen teammate to RescueFrozen.
 *   - Horde / Co-op: assigns CoopEscort (near human teammates) or HordeDefend.
 *
 * Output is strictly deterministic (stable sort by distance + tie-break on botSlot)
 * so bots never flip-flop roles frame-to-frame.
 */
void AssignTeamRoles(const TeamBotDesc *bots,
                     size_t botCount,
                     const EntityFrameCache &cache,
                     const bot_gamemode_info_t &mode,
                     const FlagInfo &redFlag,
                     const FlagInfo &blueFlag,
                     TeamRoleAssignment *outAssignments);

/* Extract live CTF red/blue flag states from entity snapshot cache */
void InspectCtfFlags(const EntityFrameCache &cache,
                     FlagInfo &redFlag,
                     FlagInfo &blueFlag);

} // namespace fntech2::bot::BotObjective
