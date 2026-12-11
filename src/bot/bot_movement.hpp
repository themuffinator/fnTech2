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
#include "nav_graph.hpp"

namespace fntech2::bot {

struct MovementOutput {
    float   forwardMove = 0.0f;  /* [-400, 400] projected onto bot's actual view yaw */
    float   sideMove = 0.0f;     /* [-400, 400] projected onto bot's actual view yaw */
    uint8_t buttons = 0;         /* BOT_BUTTON_JUMP | BOT_BUTTON_CROUCH | BOT_BUTTON_USE */
    Vec3    routeLookPoint{};
    bool    hasRouteLook = false;
    bool    requestReplan = false;
    int32_t triggerTargetEnt = -1;
};

/*
 * Check if moving along wishDir2D from bot's current position & velocity would
 * send the bot off an unsafe drop (lethal/excessive fall damage) or into lava/slime.
 * Exposed publicly for unit testing.
 */
bool IsStepSafeFromFallAndHazard(const bot_world_bridge_t &bridge,
                                 const bot_entity_snapshot_t &botSnap,
                                 const Vec3 &wishDir2D,
                                 float gravity,
                                 bool noFallingDamage,
                                 bool intentionalDropPortal);

/*
 * Decoupled movement & survival actuation controller:
 *   - Combat overrides aim/fire, NEVER routing (movement follows tactical path while
 *     layering combat strafing & projectile evasion cleanly)
 *   - Exponentially smoothed horizontal wish vector
 *   - Scaled braking (prevents reverse-accel oscillation off ledges)
 *   - Crouch-clearance under low ceilings
 *   - Portal actuation: BarrierJump, LongJump (+ strafe-jumping), Ladder, Water,
 *     certified WaterExit, Plat (with traffic reservation & waiting), Door/Button
 *   - Momentum-aware fall-damage & hazard guard
 *   - Knockback-timer-accurate air recovery sweeping live player hull toward safe ground
 *   - Stuck detection & progressive recovery
 */
MovementOutput UpdateBotMovement(BotAgent &bot,
                                 const NavGraph &graph,
                                 const bot_world_bridge_t &bridge,
                                 const EntityFrameCache &cache,
                                 const bot_gamemode_info_t &mode,
                                 PortalReservationTable &reservations,
                                 const Vec3 &combatStrafeCenter,
                                 bool hasCombatStrafeCenter,
                                 float dt,
                                 float now);

} // namespace fntech2::bot
