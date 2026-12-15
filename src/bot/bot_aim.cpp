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

#include "bot_aim.hpp"

#include <algorithm>
#include <cmath>

namespace fntech2::bot {

namespace {

const EnemyMemorySlot *FindEnemySlot(const BotAgent &bot, int32_t entnum) {
    for (uint32_t i = 0; i < bot.enemyCount; ++i) {
        if (bot.enemies[i].entnum == entnum) {
            return &bot.enemies[i];
        }
    }
    return nullptr;
}

Vec3 BotMuzzleOrigin(const bot_entity_snapshot_t &snap) {
    const float vh = (snap.viewheight != 0)
                         ? static_cast<float>(snap.viewheight)
                         : (snap.is_crouching ? kEyeHeightCrouch : kEyeHeightStand);
    return Vec3{snap.origin[0], snap.origin[1], snap.origin[2] + vh};
}

} // namespace

Vec3 ComputeLeadAimPoint(const Vec3 &muzzlePos,
                         const Vec3 &targetPos,
                         const Vec3 &targetVel,
                         const WeaponSpec &weapon,
                         float leadAccuracy,
                         float gravity) {
    if (weapon.isHitscan || weapon.projectileSpeed <= 1.0f) {
        return targetPos;
    }

    float t = Dist(muzzlePos, targetPos) / weapon.projectileSpeed;
    t = Clamp(t, 0.0f, 1.8f);

    /* 2-iteration refinement for intercept time */
    Vec3 predicted = targetPos;
    for (int iter = 0; iter < 2; ++iter) {
        predicted = targetPos + targetVel * (t * Clamp(leadAccuracy, 0.0f, 1.0f));
        t = Clamp(Dist(muzzlePos, predicted) / weapon.projectileSpeed, 0.0f, 1.8f);
    }

    /* Ballistic gravity arc compensation (e.g., Grenade Launcher) */
    if (weapon.projectileGravity > 1.0f) {
        const float g = (gravity > 1.0f) ? gravity : weapon.projectileGravity;
        predicted.z += 0.5f * g * t * t * Clamp(leadAccuracy, 0.35f, 1.0f);
    }

    /* Rocket splash aiming: aim slightly lower toward feet when target is grounded & close/mid */
    if (weapon.kind == WeaponKind::RocketLauncher || weapon.kind == WeaponKind::Phalanx) {
        if (Dist(muzzlePos, predicted) < 620.0f) {
            predicted.z -= 16.0f * Clamp(leadAccuracy, 0.25f, 1.0f);
        }
    }

    return predicted;
}

void MaybeRollHumanMistake(BotAgent &bot, float now, bool underFire) {
    if (now < bot.mistakeUntilTime) {
        return;
    }
    bot.activeMistake = MistakeKind::None;
    bot.mistakeWeapon = WeaponKind::None;

    if (now < bot.nextMistakeRollTime) {
        return;
    }
    /* Roll every 1.4 .. 2.8 seconds under combat stress */
    bot.nextMistakeRollTime = now + bot.rng.Range(1.4f, 2.8f);

    const float pressureMul = underFire ? 1.45f : 0.75f;
    const float scale = bot.traits.mistakeRateScale * pressureMul;
    if (scale <= 0.01f) {
        return;
    }

    const float r = bot.rng.NextFloat01();
    float accum = 0.0f;

    accum += bot.traits.loseTrackChance * scale;
    if (r < accum) {
        bot.activeMistake = MistakeKind::LoseTrack;
        bot.mistakeUntilTime = now + bot.rng.Range(0.28f, 0.65f);
        return;
    }

    accum += bot.traits.mistimedShotChance * scale;
    if (r < accum) {
        bot.activeMistake = MistakeKind::MistimedShot;
        bot.mistakeUntilTime = now + bot.rng.Range(0.20f, 0.45f);
        return;
    }

    accum += bot.traits.wrongWeaponChance * scale;
    if (r < accum) {
        bot.activeMistake = MistakeKind::WrongWeapon;
        bot.mistakeUntilTime = now + bot.rng.Range(0.90f, 1.80f);
        return;
    }

    accum += bot.traits.lateDodgeChance * scale;
    if (r < accum) {
        bot.activeMistake = MistakeKind::LateDodge;
        bot.mistakeUntilTime = now + bot.rng.Range(0.45f, 0.90f);
        return;
    }
}

void ApplyAimRecoilImpulse(BotAgent &bot, const WeaponSpec &weapon) {
    const float scale = bot.traits.recoilKickScale;
    float baseKick = 1.1f;
    if (weapon.kind == WeaponKind::Railgun || weapon.kind == WeaponKind::SuperShotgun) {
        baseKick = 3.2f;
    } else if (weapon.kind == WeaponKind::RocketLauncher || weapon.kind == WeaponKind::Bfg10k) {
        baseKick = 2.4f;
    } else if (weapon.kind == WeaponKind::Chaingun || weapon.kind == WeaponKind::Machinegun) {
        baseKick = 0.75f;
    }
    bot.recoilPitch = Clamp(bot.recoilPitch - baseKick * scale, -8.0f, 8.0f);
    bot.recoilYaw = Clamp(bot.recoilYaw + bot.rng.NextSigned() * baseKick * 0.45f * scale, -6.0f, 6.0f);
}

AimOutput UpdateBotAim(BotAgent &bot,
                       const WeaponSpec &activeWeapon,
                       const Vec3 &routeLookPoint,
                       bool hasRouteLook,
                       float dt,
                       float now,
                       float gravity) {
    AimOutput out{};
    const float safeDt = Clamp(dt, 0.001f, 0.10f);

    if (!bot.aimAnglesInitialized) {
        bot.viewAngles = Vec3{bot.self.viewangles};
        bot.angVel = {};
        bot.aimAnglesInitialized = true;
    }

    const Vec3 muzzle = BotMuzzleOrigin(bot.self);
    const EnemyMemorySlot *enemy = (bot.currentEnemyEnt > 0)
                                       ? FindEnemySlot(bot, bot.currentEnemyEnt)
                                       : nullptr;

    Vec3 goalAngles = bot.viewAngles;
    Vec3 aimPoint = muzzle + Vec3{64.0f, 0.0f, 0.0f};

    if (enemy && (enemy->losFresh || (enemy->losVisible && (now - enemy->lastSeenTime) < 0.75f))) {
        out.hasCombatTarget = true;
        out.losFresh = enemy->losFresh;

        /* First-order target-belief lag: fast targets naturally evade sluggish trackers */
        float tau = bot.traits.aimTrackTimeConst;
        if (bot.activeMistake == MistakeKind::LoseTrack && now < bot.mistakeUntilTime) {
            tau *= 3.2f; /* temporary tracking slip under pressure */
        }
        const float alpha = 1.0f - std::exp(-safeDt / std::max(0.015f, tau));

        if (!bot.hasTargetBelief || bot.believedTargetEnt != enemy->entnum) {
            bot.believedTargetEnt = enemy->entnum;
            bot.believedTargetPos = enemy->visibleAimPoint;
            bot.believedTargetVel = enemy->lastSeenVel * 0.5f;
            bot.hasTargetBelief = true;
        } else {
            bot.believedTargetPos = Lerp(bot.believedTargetPos, enemy->visibleAimPoint, alpha);
            bot.believedTargetVel = Lerp(bot.believedTargetVel, enemy->lastSeenVel, alpha);
        }

        aimPoint = ComputeLeadAimPoint(muzzle, bot.believedTargetPos, bot.believedTargetVel,
                                       activeWeapon, bot.traits.leadAccuracy, gravity);

        goalAngles = VectorToAngles(aimPoint - muzzle);

        /* Skill-scaled angular noise driven smoothly by continuous phase */
        const float noise = bot.traits.aimNoiseDeg;
        const float nYaw = std::sin(bot.tremorPhase * 1.37f) * noise * 0.65f +
                           std::cos(bot.tremorPhase * 2.91f) * noise * 0.35f;
        const float nPitch = std::cos(bot.tremorPhase * 1.73f) * noise * 0.55f +
                             std::sin(bot.tremorPhase * 3.17f) * noise * 0.25f;
        goalAngles.y = AngleNormalize180(goalAngles.y + nYaw);
        goalAngles.x = Clamp(goalAngles.x + nPitch, -82.0f, 82.0f);
    } else if ((now - bot.lastDamageTime) < 1.35f && bot.lastDamageDir.LengthSq() > 0.01f) {
        /* Ambush reaction: snap attention toward incoming damage direction */
        aimPoint = muzzle + bot.lastDamageDir * 256.0f;
        goalAngles = VectorToAngles(bot.lastDamageDir);
        bot.hasTargetBelief = false;
        bot.watchTargetValid = false;
    } else if ((now - bot.heardTime) < 1.35f && bot.heardPriority >= 1.5f) {
        /* Hearing orientation: look toward approximate sound origin (never grants blind fire) */
        const Vec3 dir = (bot.heardOrigin + Vec3{0.0f, 0.0f, 16.0f} - muzzle);
        if (dir.LengthSq() > 64.0f) {
            aimPoint = bot.heardOrigin + Vec3{0.0f, 0.0f, 16.0f};
            goalAngles = VectorToAngles(dir);
        }
        bot.hasTargetBelief = false;
        bot.watchTargetValid = false;
    } else if (hasRouteLook) {
        /* Eye-height route look-ahead */
        const Vec3 eyeTarget{routeLookPoint.x, routeLookPoint.y, routeLookPoint.z + kEyeHeightStand};
        const Vec3 dir = eyeTarget - muzzle;
        if (dir.Length2DSq() > 36.0f) {
            aimPoint = eyeTarget;
            goalAngles = VectorToAngles(dir);
            goalAngles.x = Clamp(goalAngles.x, -45.0f, 45.0f);
        }
        bot.hasTargetBelief = false;
        bot.watchTargetValid = false;
    } else {
        /* Idle / waiting watch-sweeping: pick an absolute sweep target yaw and hold it */
        if (!bot.watchTargetValid || now >= bot.nextWatchSweepTime) {
            bot.watchSweepOffset = bot.rng.Range(-55.0f, 55.0f);
            bot.watchTargetYaw = AngleNormalize180(bot.viewAngles.y + bot.watchSweepOffset);
            bot.watchTargetValid = true;
            bot.nextWatchSweepTime = now + bot.rng.Range(1.2f, 2.6f);
        }
        goalAngles.x = 0.0f;
        goalAngles.y = bot.watchTargetYaw;
        bot.hasTargetBelief = false;
    }

    /* Continuous hand tremor + decaying recoil kick */
    bot.tremorPhase += safeDt * 5.2f;
    const float tremorPitch = std::sin(bot.tremorPhase * 2.1f) * bot.traits.handTremorDeg;
    const float tremorYaw = std::cos(bot.tremorPhase * 1.8f) * bot.traits.handTremorDeg;

    const float recoilDecay = std::exp(-safeDt * 8.5f);
    bot.recoilPitch *= recoilDecay;
    bot.recoilYaw *= recoilDecay;

    const float targetPitch = Clamp(goalAngles.x + tremorPitch + bot.recoilPitch, -85.0f, 85.0f);
    const float targetYaw = AngleNormalize180(goalAngles.y + tremorYaw + bot.recoilYaw);

    /* Slew-capped spring-damper angular physics (pitch & yaw) */
    const float kSpring = bot.traits.turnAccelDeg * 0.085f;
    const float kDamp = bot.traits.turnDamping;
    const float maxSpeed = bot.traits.turnSpeedDeg;
    const float maxAccel = bot.traits.turnAccelDeg;

    auto stepAxis = [&](float &angle, float &vel, float target, bool wrap) {
        const float err = wrap ? AngleDelta(target, angle) : (target - angle);
        const float accel = Clamp(err * kSpring - vel * kDamp, -maxAccel, maxAccel);
        vel = Clamp(vel + accel * safeDt, -maxSpeed, maxSpeed);
        const float step = vel * safeDt;
        if (std::fabs(err) < 0.25f && std::fabs(vel) < 8.0f) {
            angle = target;
            vel = 0.0f;
        } else {
            angle = wrap ? AngleNormalize180(angle + step) : Clamp(angle + step, -85.0f, 85.0f);
        }
    };

    stepAxis(bot.viewAngles.x, bot.angVel.x, targetPitch, false);
    stepAxis(bot.viewAngles.y, bot.angVel.y, targetYaw, true);
    bot.viewAngles.z = 0.0f;

    /* Compute actual aim direction & angular error relative to true enemy lead point */
    AngleVectors(bot.viewAngles, &out.aimDirection, nullptr, nullptr);
    out.desiredViewAngles = bot.viewAngles;
    out.aimWorldPoint = aimPoint;

    if (out.hasCombatTarget) {
        const Vec3 trueDir = (aimPoint - muzzle).Normalized();
        const float cosErr = Clamp(out.aimDirection.Dot(trueDir), -1.0f, 1.0f);
        out.angleErrorDeg = std::acos(cosErr) * kRad2Deg;

        if (out.angleErrorDeg <= bot.traits.fireConeDeg && now >= bot.reactionReadyTime) {
            bot.inFireConeTime += safeDt;
        } else {
            bot.inFireConeTime = std::max(0.0f, bot.inFireConeTime - safeDt * 2.5f);
        }

        const bool mistimed = (bot.activeMistake == MistakeKind::MistimedShot && now < bot.mistakeUntilTime);
        out.settledInFireCone = !mistimed && (bot.inFireConeTime >= bot.traits.aimSettleTime);
    } else {
        bot.inFireConeTime = 0.0f;
        out.angleErrorDeg = 180.0f;
        out.settledInFireCone = false;
    }

    return out;
}

} // namespace fntech2::bot
