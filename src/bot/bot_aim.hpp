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

namespace fntech2::bot {

struct AimOutput {
    Vec3    desiredViewAngles{};
    Vec3    aimWorldPoint{};
    Vec3    aimDirection{};
    float   angleErrorDeg = 180.0f;
    bool    hasCombatTarget = false;
    bool    settledInFireCone = false;
    bool    losFresh = false;
};

/* Predict projectile intercept point with gravity compensation & leadAccuracy scaling */
Vec3 ComputeLeadAimPoint(const Vec3 &muzzlePos,
                         const Vec3 &targetPos,
                         const Vec3 &targetVel,
                         const WeaponSpec &weapon,
                         float leadAccuracy,
                         float gravity);

/* Roll bounded under-pressure human mistake (LOSETRACK / MISTIMEDSHOT / WRONGWEAPON / LATEDODGE) */
void MaybeRollHumanMistake(BotAgent &bot, float now, bool underFire);

/* Apply shot recoil impulse to bot's aim state */
void ApplyAimRecoilImpulse(BotAgent &bot, const WeaponSpec &weapon);

/*
 * Update human aim physics:
 *   - First-order target-belief lag (aimTrackTimeConst)
 *   - Projectile lead + skill-scaled aim noise
 *   - Slew-capped spring-damper angular turning (turnSpeed/turnAccel/turnDamping)
 *   - Continuous hand tremor + shot recoil decay
 *   - Aim settle timer inside fire cone
 *   - Eye-height route look-ahead and idle watch-sweeping when no enemy visible
 */
AimOutput UpdateBotAim(BotAgent &bot,
                       const WeaponSpec &activeWeapon,
                       const Vec3 &routeLookPoint,
                       bool hasRouteLook,
                       float dt,
                       float now,
                       float gravity);

} // namespace fntech2::bot
