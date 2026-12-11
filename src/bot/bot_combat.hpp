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

namespace fntech2::bot::BotCombat {

enum class ShotRejectReason : uint8_t {
    Safe = 0,
    UnderwaterDischarge,
    BlockedByWall,
    TeammateInLineOfFire,
    RailgunTeammateBehindTarget,
    TeammateSplashFriendlyFire,
    TeammateVoidKnockback,
    SelfSplashLethal
};

struct ShotSafetyResult {
    bool                safe = false;
    ShotRejectReason    reason = ShotRejectReason::Safe;
    Vec3                predictedImpact{};
    float               estimatedSelfDamage = 0.0f;
};

struct ProjectileThreat {
    bool    active = false;
    Vec3    dodgeDir{};
    float   urgency = 0.0f;
    int32_t threatEnt = -1;
};

struct WeaponChoice {
    WeaponKind      weapon = WeaponKind::Blaster;
    TriggerCadence  cadence = TriggerCadence::Hold;
    float           score = 0.0f;
};

/*
 * Stateless shot safety verifier along the ACTUAL view/muzzle axis:
 *   - Uses real projectile speed, gravity, and bounding radius
 *   - Rejects piercing railgun shots if a teammate stands BEHIND the target
 *   - Rejects explosive shots whose knockback would launch a teammate into a void
 *     or lava/slime even when friendly fire is disabled
 *   - Checks whether solid cover blocks self-splash before rejecting
 *   - Scales self-splash for Quad/damage-boost powerups
 *   - Refuses useless wall impacts behind cover (unless doorwaySuppressionAllowed)
 *   - Enforces underwater discharge guard for electric/beam weapons
 */
ShotSafetyResult EvaluateShotSafety(const bot_world_bridge_t &bridge,
                                    const bot_entity_snapshot_t &botSnap,
                                    const WeaponSpec &weapon,
                                    const Vec3 &muzzleOrigin,
                                    const Vec3 &aimDir,
                                    int32_t targetEnt,
                                    const Vec3 &targetPos,
                                    const EntityFrameCache &entities,
                                    const bot_gamemode_info_t &mode,
                                    bool doorwaySuppressionAllowed);

/*
 * Scan incoming projectiles and resting explosives (rockets, grenades, prox mines,
 * BFG orbs) with wall-interception checks; produces perpendicular/away dodge direction.
 */
ProjectileThreat ScanProjectileThreats(const bot_world_bridge_t &bridge,
                                       const bot_entity_snapshot_t &botSnap,
                                       const EntityFrameCache &entities);

/*
 * Contextual weapon scorer:
 *   - Range curve fit
 *   - Low-HP hitscan finisher bonus
 *   - Airborne target bonus for hitscan / penalty for ground splash
 *   - Multi-enemy splash cluster bonus
 *   - Self-low-HP splash safety penalty
 *   - Underwater electric/beam discharge guard
 *   - Personality weaponBias[w]
 *   - Switch hysteresis for current weapon
 */
WeaponChoice SelectBestWeapon(const bot_entity_snapshot_t &botSnap,
                              WeaponKind currentWeapon,
                              float targetDist,
                              float targetHealth,
                              bool targetAirborne,
                              int32_t enemyClusterCount,
                              const BotTraits &traits,
                              const WeaponCatalog &catalog,
                              const bot_gamemode_info_t &mode);

/* Estimate bot's relative combat advantage in [-1, +1] for fight-or-flight decisions */
float ComputeCombatAdvantage(const bot_entity_snapshot_t &botSnap,
                             const EnemyMemorySlot &enemy,
                             WeaponKind activeWeapon,
                             const WeaponCatalog &catalog);

} // namespace fntech2::bot::BotCombat
