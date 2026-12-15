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

#include "bot_movement.hpp"
#include "bot_physics.hpp"

#include <algorithm>
#include <cmath>

namespace fntech2::bot {

namespace {

constexpr float kMoveCmdMax = 400.0f;

/* SVFL_MOVESTATE bits mirrored from inc/shared/game.h without pulling game.h */
constexpr uint64_t kSvflMoveTop = (1ULL << 21);
constexpr uint64_t kSvflMoveBottom = (1ULL << 22);

bool NeedsCrouchForClearance(const bot_world_bridge_t &bridge,
                             const Vec3 &origin,
                             const Vec3 &dir2D,
                             int32_t passEnt) {
    if (!bridge.trace) {
        return false;
    }
    const Vec3 probe = origin + dir2D * 28.0f;
    float s[3], e[3], standMin[3], standMax[3], crouchMax[3];
    origin.ToArray(s);
    probe.ToArray(e);
    kPlayerMins.ToArray(standMin);
    kPlayerStandMaxs.ToArray(standMax);
    kPlayerCrouchMaxs.ToArray(crouchMax);

    const bot_trace_t standTr = bridge.trace(bridge.user_data, s, standMin, standMax, e, passEnt, BOT_MASK_DEADSOLID);
    if (standTr.fraction >= 0.92f && !standTr.startsolid) {
        return false;
    }
    const bot_trace_t crouchTr = bridge.trace(bridge.user_data, s, standMin, crouchMax, e, passEnt, BOT_MASK_DEADSOLID);
    return !crouchTr.startsolid && crouchTr.fraction > standTr.fraction + 0.15f;
}

bool HasLowStepObstacleAhead(const bot_world_bridge_t &bridge,
                             const Vec3 &origin,
                             const Vec3 &dir2D,
                             int32_t passEnt) {
    if (!bridge.trace) {
        return false;
    }
    const Vec3 lowStart = origin + Vec3{0.0f, 0.0f, 4.0f};
    const Vec3 lowEnd = lowStart + dir2D * 34.0f;
    const Vec3 highStart = origin + Vec3{0.0f, 0.0f, 38.0f};
    const Vec3 highEnd = highStart + dir2D * 44.0f;

    float ls[3], le[3], hs[3], he[3];
    const float mins[3] = {-14.0f, -14.0f, -10.0f};
    const float maxs[3] = {14.0f, 14.0f, 10.0f};
    lowStart.ToArray(ls);
    lowEnd.ToArray(le);
    highStart.ToArray(hs);
    highEnd.ToArray(he);

    const bot_trace_t lowTr = bridge.trace(bridge.user_data, ls, mins, maxs, le, passEnt, BOT_MASK_DEADSOLID);
    if (lowTr.fraction >= 0.90f || lowTr.plane_normal[2] >= kMinStepNormal) {
        return false;
    }
    const bot_trace_t highTr = bridge.trace(bridge.user_data, hs, mins, maxs, he, passEnt, BOT_MASK_DEADSOLID);
    return !highTr.startsolid && highTr.fraction >= 0.90f;
}

} // namespace

bool IsStepSafeFromFallAndHazard(const bot_world_bridge_t &bridge,
                                 const bot_entity_snapshot_t &botSnap,
                                 const Vec3 &wishDir2D,
                                 float gravity,
                                 bool noFallingDamage,
                                 bool intentionalDropPortal) {
    if (!bridge.trace || wishDir2D.Length2DSq() < 0.01f) {
        return true;
    }

    const Vec3 origin{botSnap.origin};
    const Vec3 vel{botSnap.velocity};
    const Vec3 dir = wishDir2D.Normalized2D();

    /* Momentum-aware look-ahead distance scales with horizontal speed */
    const float speed2D = vel.Length2D();
    const float probeDist = Clamp(26.0f + speed2D * 0.14f, 26.0f, 76.0f);
    const Vec3 probeOrigin = origin + dir * probeDist + Vec3{0.0f, 0.0f, kStepSize};

    /* Quick hazard contents check at foot level and shallow recessed pool level */
    if (bridge.point_contents) {
        float footProbe[3] = {probeOrigin.x, probeOrigin.y, origin.z - 16.0f};
        float deepProbe[3] = {probeOrigin.x, probeOrigin.y, origin.z - 40.0f};
        if ((bridge.point_contents(bridge.user_data, footProbe) & BOT_MASK_HAZARD) ||
            (bridge.point_contents(bridge.user_data, deepProbe) & BOT_MASK_HAZARD)) {
            return false;
        }
    }

    /* 2-trace downward floor fast path: verify BOTH a near step (24u, catches narrow lava
     * trenches) and the momentum carry-over point have safe solid ground without hazard. */
    {
        const float carryDist = std::max(speed2D, 180.0f) * 0.14f;
        const Vec3 nearOrigin = origin + dir * 24.0f + Vec3{0.0f, 0.0f, kStepSize};
        const Vec3 fastOrigin = probeOrigin + dir * carryDist;
        const float tightMn[3] = {-4.0f, -4.0f, kPlayerMinsZ};
        const float tightMx[3] = { 4.0f,  4.0f, kPlayerStandMaxsZ};

        auto probeFlatSafe = [&](const Vec3 &start) -> bool {
            float ps[3], pe[3];
            start.ToArray(ps);
            const Vec3 quickEnd{start.x, start.y, origin.z - (kStepSize + 14.0f)};
            quickEnd.ToArray(pe);
            const bot_trace_t floorTr = bridge.trace(bridge.user_data, ps, tightMn, tightMx, pe,
                                                     botSnap.entnum, BOT_MASK_DEADSOLID);
            if (floorTr.startsolid || floorTr.allsolid || floorTr.fraction >= 1.0f ||
                floorTr.plane_normal[2] < kMinStepNormal ||
                (origin.z - floorTr.endpos[2]) > kStepSize + 12.0f) {
                return false;
            }
            if (bridge.point_contents) {
                float landPt[3] = {floorTr.endpos[0], floorTr.endpos[1],
                                   floorTr.endpos[2] + kPlayerMinsZ + 4.0f};
                if (bridge.point_contents(bridge.user_data, landPt) & BOT_MASK_HAZARD) {
                    return false;
                }
            }
            return true;
        };

        if (probeFlatSafe(nearOrigin) && probeFlatSafe(fastOrigin)) {
            return true;
        }
    }

    /* Sample actual landing floor along current/expected horizontal velocity */
    const Vec3 sampleVel{dir.x * std::max(speed2D, 180.0f),
                         dir.y * std::max(speed2D, 180.0f),
                         std::min(vel.z, 0.0f)};
    Vec3 landPos{};
    float impactVz = 0.0f;
    uint32_t landContents = 0u;
    const bool landed = SampleLandingFloor(bridge, probeOrigin, sampleVel,
                                           gravity > 1.0f ? gravity : kDefaultGravity,
                                           botSnap.entnum, &landPos, &impactVz, &landContents);
    if (!landed) {
        return false; /* Bottomless void! */
    }
    if (landContents & BOT_MASK_HAZARD) {
        return false; /* Lava or slime pit! */
    }

    const float dropZ = origin.z - landPos.z;
    if (dropZ <= kStepSize + 12.0f) {
        return true;
    }

    const uint8_t landWater = (landContents & BOT_CONTENTS_WATER) ? 2u : 0u;
    const int32_t fallDmg = PredictFallDamage(impactVz, landWater, noFallingDamage);

    /* Never take fatal fall damage */
    const int32_t effHp = std::max(1, botSnap.health) + std::max(0, botSnap.armor_value) / 2;
    if (fallDmg >= effHp - 8) {
        return false;
    }

    /* Unintentional drops: avoid taking non-trivial fall damage or tumbling off catwalks */
    if (!intentionalDropPortal) {
        if (fallDmg >= 15) {
            return false;
        }
        if (dropZ > 150.0f && !botSnap.in_water) {
            return false;
        }
    }

    return true;
}

MovementOutput UpdateBotMovement(BotAgent &bot,
                                 const NavGraph &graph,
                                 const bot_world_bridge_t &bridge,
                                 const EntityFrameCache &cache,
                                 const bot_gamemode_info_t &mode,
                                 PortalReservationTable &reservations,
                                 const Vec3 &combatStrafeCenter,
                                 bool hasCombatStrafeCenter,
                                 float dt,
                                 float now) {
    MovementOutput out{};
    const float safeDt = Clamp(dt, 0.001f, 0.10f);
    const Vec3 origin{bot.self.origin};
    const Vec3 vel{bot.self.velocity};
    const float gravity = (mode.gravity > 1.0f) ? mode.gravity : kDefaultGravity;
    const bool noFalling = (mode.dmflags & BOT_DMFLAG_NO_FALLING) != 0;

    /* Helper: convert desired world horizontal wish vector into view-relative forward/side */
    auto projectWorldToCmd = [&](const Vec3 &worldWish, float speedScale) {
        /* Exponentially smooth horizontal wish vector to prevent erratic twitching */
        const float smoothAlpha = 1.0f - std::exp(-safeDt * 14.0f);
        bot.smoothMoveWorld = Lerp(bot.smoothMoveWorld, worldWish, smoothAlpha);

        Vec3 fwd{}, right{};
        AngleVectors({0.0f, bot.viewAngles.y, 0.0f}, &fwd, &right, nullptr);
        const float fDot = bot.smoothMoveWorld.x * fwd.x + bot.smoothMoveWorld.y * fwd.y;
        const float rDot = bot.smoothMoveWorld.x * right.x + bot.smoothMoveWorld.y * right.y;
        out.forwardMove = Clamp(fDot * kMoveCmdMax * speedScale, -kMoveCmdMax, kMoveCmdMax);
        out.sideMove = Clamp(rDot * kMoveCmdMax * speedScale, -kMoveCmdMax, kMoveCmdMax);
    };

    /* 1. Track knockback / unexpected airborne state for air recovery */
    if (!bot.self.on_ground && !bot.self.in_water && !bot.self.on_ladder) {
        if (!bot.inAirUnexpected) {
            bot.airStartTime = now;
            /* Knockback or knocked off ledge if we didn't intentionally jump recently */
            bot.inAirUnexpected = (now > bot.jumpCooldownUntil + 0.15f) ||
                                  ((now - bot.lastDamageTime) < 0.35f);
        }
    } else {
        bot.inAirUnexpected = false;
    }

    /* 2. Advance path waypoints */
    const bool hasPath = bot.path.Valid() && bot.waypointIdx < bot.path.waypoints.size();

    if (hasPath) {
        while (bot.waypointIdx < bot.path.waypoints.size()) {
            const NavWaypoint &wp = bot.path.waypoints[bot.waypointIdx];
            const float d2d = Dist2D(origin, wp.pos);
            const float dz = std::fabs((origin.z + kPlayerMinsZ) - wp.pos.z);

            float arriveR = 26.0f;
            float arriveZ = 48.0f;
            if (wp.portalIndex >= 0 && wp.portalIndex < static_cast<int32_t>(graph.Portals().size())) {
                const NavPortal &p = graph.Portals()[static_cast<size_t>(wp.portalIndex)];
                if (p.type == PortalType::Plat || p.type == PortalType::Teleport) {
                    arriveR = 32.0f;
                    arriveZ = 56.0f;
                } else if (p.type == PortalType::Ladder || p.type == PortalType::WaterExit) {
                    arriveR = 34.0f;
                    arriveZ = 64.0f;
                }
            }
            if (wp.inVolume) {
                arriveR = 38.0f;
                arriveZ = 44.0f;
            }

            if (d2d <= arriveR && dz <= arriveZ) {
                if (bot.reservedPortalIdx >= 0 && bot.reservedPortalIdx == wp.portalIndex) {
                    reservations.Release(bot.reservedPortalIdx, bot.clientNum);
                    bot.reservedPortalIdx = -1;
                    bot.waitingForPlat = false;
                    bot.ridingPlat = false;
                }
                bot.RememberNode(wp.node);
                ++bot.waypointIdx;
                bot.stuckTime = 0.0f;
                bot.stuckRecoveryStep = 0;
            } else {
                break;
            }
        }
    }

    /* Compute route look-ahead point at eye height (1..2 waypoints ahead) */
    if (bot.path.Valid() && bot.waypointIdx < bot.path.waypoints.size()) {
        const size_t lookIdx = std::min(bot.waypointIdx + 1, bot.path.waypoints.size() - 1);
        out.routeLookPoint = bot.path.waypoints[lookIdx].pos;
        out.hasRouteLook = true;
    }

    /* 3. Unexpected airborne knockback recovery: steer live hull back toward safe ground poly */
    if (bot.inAirUnexpected && (now - bot.airStartTime) < 1.8f && graph.Ready()) {
        Vec3 landPos{};
        float impactVz = 0.0f;
        uint32_t landContents = 0u;
        const bool landed = SampleLandingFloor(bridge, origin, vel, gravity, bot.entnum,
                                               &landPos, &impactVz, &landContents);
        const bool landingUnsafe = !landed || (landContents & BOT_MASK_HAZARD) != 0 ||
                                   PredictFallDamage(impactVz, 0, noFalling) >= 25;
        if (landingUnsafe) {
            const int32_t safePoly = graph.FindNearestNode(origin, 280.0f, 96.0f, 160.0f, BOT_PFLAG_WALK, false);
            if (safePoly >= 0) {
                const Vec3 safePt = graph.NodePosition(safePoly);
                const Vec3 airWish = ComputeAirControlWishDir(origin, vel, safePt,
                                                              std::max(1.0f, mode.air_accelerate));
                projectWorldToCmd(airWish, 1.0f);
                return out;
            }
        }
    }

    /* 4. Determine active navigation target & portal semantics */
    Vec3 targetPos = bot.goalPos;
    const NavPortal *activePortal = nullptr;
    int32_t activePortalIdx = -1;
    bool targetIsVolume = false;
    bool targetRequiresCrouch = false;
    bool intentionalDrop = false;
    bool bypassFallGuard = false;
    bool targetPolyInlandSafe = false;

    if (bot.path.Valid() && bot.waypointIdx < bot.path.waypoints.size()) {
        const NavWaypoint &wp = bot.path.waypoints[bot.waypointIdx];
        targetPos = wp.pos;
        targetIsVolume = wp.inVolume;
        if (wp.node >= 0 && wp.node < graph.GroundNodeCount()) {
            const NavPoly &poly = graph.Ground().polys[static_cast<size_t>(wp.node)];
            targetRequiresCrouch = (poly.flags & kPolyFlagCrouch) != 0;
            targetPolyInlandSafe = (poly.rimPenalty < 0.01f) &&
                                   ((poly.flags & (kPolyFlagRim | kPolyFlagLava | kPolyFlagSlime | kPolyFlagWater)) == 0);
        }
        if (wp.portalIndex >= 0 && wp.portalIndex < static_cast<int32_t>(graph.Portals().size())) {
            activePortalIdx = wp.portalIndex;
            activePortal = &graph.Portals()[static_cast<size_t>(wp.portalIndex)];
            intentionalDrop = (activePortal->type == PortalType::WalkOffLedge);
        }
    }

    if (!activePortal || activePortal->type != PortalType::Plat) {
        bot.waitingForPlat = false;
        bot.ridingPlat = false;
    }

    Vec3 toTarget = targetPos - origin;
    const float dist2D = toTarget.Length2D();
    Vec3 wishDir = toTarget.Normalized2D();
    float speedScale = 1.0f;

    /* 5. Portal-specific physics actuation */
    if (activePortal) {
        switch (activePortal->type) {
        case PortalType::Plat: {
            /* Reserve lift traffic so multiple bots queue instead of jamming the platform */
            if (bot.reservedPortalIdx >= 0 && bot.reservedPortalIdx != activePortalIdx) {
                reservations.Release(bot.reservedPortalIdx, bot.clientNum);
                bot.reservedPortalIdx = -1;
            }
            if (!reservations.TryReserve(activePortalIdx, bot.clientNum, now, 3.0f)) {
                /* Wait respectfully off-platform */
                bot.ridingPlat = false;
                if (!bot.waitingForPlat) {
                    bot.waitingForPlat = true;
                    bot.platWaitStartTime = now;
                }
                if ((now - bot.platWaitStartTime) > 3.5f) {
                    bot.waitingForPlat = false;
                    out.requestReplan = true;
                }
                projectWorldToCmd({}, 0.0f);
                return out;
            }
            bot.reservedPortalIdx = activePortalIdx;

            const bot_entity_snapshot_t *plat = (activePortal->entnum > 0)
                                                    ? cache.Find(activePortal->entnum)
                                                    : nullptr;
            const bool onPlat = (bot.self.ground_num > 0 && bot.self.ground_num == activePortal->entnum);
            const bool atBottom = !plat || ((plat->ent_flags & kSvflMoveBottom) != 0) ||
                                  (plat->absmax[2] <= activePortal->start.z + 28.0f);
            const bool atTop = plat && (((plat->ent_flags & kSvflMoveTop) != 0) ||
                                        (plat->absmax[2] >= activePortal->end.z - 28.0f));

            if (onPlat) {
                bot.waitingForPlat = false;
                bot.ridingPlat = true;
                if (!atTop) {
                    /* Hold steady near platform center while riding up */
                    const Vec3 platCenter = plat
                                                ? ((Vec3{plat->absmin} + Vec3{plat->absmax}) * 0.5f)
                                                : ((activePortal->entityMins + activePortal->entityMaxs) * 0.5f);
                    const float cDist = Dist2D(origin, platCenter);
                    const float brake = ComputeScaledBrakeFactor(cDist, vel.Length2D(), 14.0f);
                    projectWorldToCmd((platCenter - origin).Normalized2D(), brake * 0.5f);
                    return out;
                }
                /* At top -> walk cleanly off toward activePortal->end */
                wishDir = (activePortal->end - origin).Normalized2D();
            } else {
                bot.ridingPlat = false;
                const float dStart = Dist2D(origin, activePortal->start);
                if (!atBottom && dStart < 96.0f) {
                    /* Wait near entry until platform lowers */
                    if (!bot.waitingForPlat) {
                        bot.waitingForPlat = true;
                        bot.platWaitStartTime = now;
                    }
                    if ((now - bot.platWaitStartTime) > 5.0f) {
                        reservations.Release(activePortalIdx, bot.clientNum);
                        bot.reservedPortalIdx = -1;
                        bot.waitingForPlat = false;
                        out.requestReplan = true;
                    }
                    projectWorldToCmd({}, 0.0f);
                    return out;
                }
                bot.waitingForPlat = false;
                wishDir = (activePortal->start - origin).Normalized2D();
                if (dStart < 48.0f) {
                    speedScale = ComputeScaledBrakeFactor(dStart, vel.Length2D(), 16.0f);
                }
            }
            break;
        }

        case PortalType::Pusher: {
            if (bot.reservedPortalIdx >= 0 && bot.reservedPortalIdx != activePortalIdx) {
                reservations.Release(bot.reservedPortalIdx, bot.clientNum);
                bot.reservedPortalIdx = -1;
            }
            if (reservations.TryReserve(activePortalIdx, bot.clientNum, now, 1.5f)) {
                bot.reservedPortalIdx = activePortalIdx;
            }
            if (!bot.self.on_ground && origin.z > activePortal->start.z + 24.0f) {
                /* Airborne off jump pad: guide gently toward landing point */
                wishDir = ComputeAirControlWishDir(origin, vel, activePortal->end,
                                                   std::max(1.0f, mode.air_accelerate));
            } else if (Dist2D(origin, activePortal->start) < 96.0f) {
                bypassFallGuard = true;
            }
            break;
        }

        case PortalType::Door: {
            if (activePortal->entnum > 0) {
                const bot_entity_snapshot_t *door = cache.Find(activePortal->entnum);
                if (door && door->is_locked_door) {
                    out.requestReplan = true;
                } else if (activePortal->triggerEntnum > 0 && Dist(origin, activePortal->start) < 96.0f) {
                    out.buttons |= BOT_BUTTON_USE;
                    out.triggerTargetEnt = activePortal->triggerEntnum;
                }
            }
            break;
        }

        case PortalType::Ladder: {
            /* Align toward ladder & press jump/forward to ascend */
            const bool climbingUp = activePortal->end.z > origin.z + 12.0f;
            wishDir = (activePortal->end - origin).Normalized2D();
            if (bot.self.on_ladder || Dist2D(origin, activePortal->start) < 42.0f) {
                if (climbingUp) {
                    out.buttons |= BOT_BUTTON_JUMP;
                }
            }
            break;
        }

        case PortalType::WaterExit: {
            /* Face certified ledge normal + forward + jump for Q2 PM_CheckWaterJump */
            wishDir = activePortal->normal.Length2DSq() > 0.01f
                          ? activePortal->normal.Normalized2D()
                          : (activePortal->end - origin).Normalized2D();
            if (bot.self.in_water || bot.self.waterlevel > 0) {
                out.buttons |= BOT_BUTTON_JUMP;
            }
            break;
        }

        case PortalType::BarrierJump:
        case PortalType::LongJump: {
            const float dTakeoff = Dist2D(origin, activePortal->start);
            const Vec3 jumpDir = (activePortal->end - activePortal->start).Normalized2D();
            if (dTakeoff < 72.0f && (jumpDir.Length2DSq() < 0.01f || wishDir.Dot(jumpDir) > 0.5f)) {
                bypassFallGuard = true;
            }
            if (bot.self.on_ground && dTakeoff < 42.0f && now >= bot.jumpCooldownUntil) {
                out.buttons |= BOT_BUTTON_JUMP;
                bot.jumpCooldownUntil = now + 0.35f;
            } else if (!bot.self.on_ground) {
                if ((activePortal->flags & kPortalFlagStrafeJump) && bot.traits.strafeJumpSkill > 0.3f) {
                    wishDir = ComputeStrafeJumpWishDir(vel, (activePortal->end - origin).Normalized2D(),
                                                       kMaxRunSpeed, std::max(1.0f, mode.air_accelerate),
                                                       safeDt, bot.strafeJumpSign);
                } else {
                    wishDir = ComputeAirControlWishDir(origin, vel, activePortal->end,
                                                       std::max(1.0f, mode.air_accelerate));
                }
            }
            break;
        }

        case PortalType::WaterEntry:
            if (Dist2D(origin, activePortal->start) < 72.0f) {
                bypassFallGuard = true;
            }
            break;

        case PortalType::WalkOffLedge:
            intentionalDrop = true;
            break;

        default:
            break;
        }
    }

    /* 6. Water swimming 3D vertical control & hazard/drowning emergency jump */
    if (bot.self.in_water || bot.self.waterlevel >= 2 || targetIsVolume) {
        if (bot.goalType == BotGoalType::EmergencyEscape || targetPos.z > origin.z + 18.0f) {
            out.buttons |= BOT_BUTTON_JUMP;
        } else if (targetPos.z < origin.z - 28.0f) {
            out.buttons |= BOT_BUTTON_CROUCH;
        }
    } else if (bot.goalType == BotGoalType::EmergencyEscape && bot.self.on_ground &&
               now >= bot.jumpCooldownUntil) {
        /* Hop out of shallow lava/slime pools onto safe ledges */
        out.buttons |= BOT_BUTTON_JUMP;
        bot.jumpCooldownUntil = now + 0.35f;
    }

    /* 6b. Freeze Tag rescue hold: brake within thaw radius and pulse BUTTON_USE */
    if (bot.goalType == BotGoalType::TeamObjective && bot.teamRole == BotTeamRole::RescueFrozen) {
        const float thawDist = Dist(origin, bot.goalPos);
        if (thawDist <= 84.0f) {
            if (thawDist <= 56.0f) {
                speedScale = ComputeScaledBrakeFactor(thawDist, vel.Length2D(), 24.0f);
            }
            if (now >= bot.nextThawUseTime) {
                out.buttons |= BOT_BUTTON_USE;
                bot.nextThawUseTime = now + 0.40f;
            }
        }
    }

    /* 7. Layer combat strafing & projectile dodging WITHOUT abandoning tactical path */
    if (now < bot.dodgeUntilTime && bot.dodgeDir.Length2DSq() > 0.01f) {
        /* Blend strong dodge impulse while keeping general route awareness */
        wishDir = (wishDir * 0.25f + bot.dodgeDir.Normalized2D() * 0.95f).Normalized2D();
        if (bot.self.on_ground && bot.traits.jumpBias > 0.45f && now >= bot.jumpCooldownUntil &&
            bot.rng.NextFloat01() < 0.25f) {
            out.buttons |= BOT_BUTTON_JUMP;
            bot.jumpCooldownUntil = now + 0.55f;
        }
    } else if (hasCombatStrafeCenter && !activePortal && !bot.self.on_ladder && !bot.self.in_water) {
        if (now >= bot.nextStrafeFlipTime) {
            bot.strafeDir = -bot.strafeDir;
            const float basePeriod = 1.0f / std::max(0.4f, bot.traits.strafeFreqHz);
            bot.nextStrafeFlipTime = now + bot.rng.Range(basePeriod * 0.55f, basePeriod * 1.35f);
        }
        const Vec3 toEnemy = (combatStrafeCenter - origin).Normalized2D();
        const Vec3 perp{-toEnemy.y * static_cast<float>(bot.strafeDir),
                        toEnemy.x * static_cast<float>(bot.strafeDir),
                        0.0f};
        const float strafeWeight = bot.traits.strafeBias * 0.58f;
        if (dist2D > 40.0f) {
            wishDir = (wishDir + perp * strafeWeight).Normalized2D();
        } else {
            wishDir = perp;
        }

        /* Optional crouch-dodge jitter for higher-skill skirmishers */
        if (bot.self.on_ground && bot.traits.crouchDodgeBias > 0.25f &&
            (now - bot.lastDamageTime) < 0.4f && bot.rng.NextFloat01() < bot.traits.crouchDodgeBias * 0.15f) {
            bot.crouchHoldUntil = now + 0.22f;
        }
    }

    /* 8. Strafe-jumping on wide open corridors for high-skill roamers/rushers */
    if (!activePortal && bot.self.on_ground && dist2D > 260.0f &&
        bot.traits.strafeJumpSkill > 0.55f && vel.Length2D() > 240.0f &&
        !targetRequiresCrouch && now >= bot.jumpCooldownUntil) {
        /* Only strafe-jump if current poly is safely inland (no rim penalty) */
        const int32_t curPoly = (bot.path.Valid() && bot.waypointIdx < bot.path.waypoints.size())
                                    ? bot.path.waypoints[bot.waypointIdx].node
                                    : -1;
        const bool safeOpen = (curPoly >= 0 && curPoly < graph.GroundNodeCount())
                                  ? (graph.Ground().polys[static_cast<size_t>(curPoly)].rimPenalty < 0.05f)
                                  : false;
        if (safeOpen && bot.rng.NextFloat01() < bot.traits.strafeJumpSkill * 0.35f) {
            out.buttons |= BOT_BUTTON_JUMP;
            bot.strafeJumpSign = -bot.strafeJumpSign;
            bot.jumpCooldownUntil = now + 0.50f;
        }
    } else if (!activePortal && !bot.self.on_ground && !bot.self.in_water &&
               bot.traits.strafeJumpSkill > 0.55f && dist2D > 160.0f) {
        wishDir = ComputeStrafeJumpWishDir(vel, wishDir, kMaxRunSpeed,
                                           std::max(1.0f, mode.air_accelerate),
                                           safeDt, bot.strafeJumpSign);
    }

    /* 9. Scaled braking when arriving at final non-combat goal point (prevents ledge oscillation) */
    if (!hasCombatStrafeCenter && (!bot.path.Valid() || bot.waypointIdx + 1 >= bot.path.waypoints.size())) {
        if (dist2D < 52.0f) {
            speedScale = ComputeScaledBrakeFactor(dist2D, vel.Length2D(), 18.0f);
        }
    }

    /* 10. Crouch clearance under low ceilings/ducts (throttled when not already crouching) */
    if (targetRequiresCrouch || now < bot.crouchHoldUntil) {
        out.buttons |= BOT_BUTTON_CROUCH;
    } else {
        if (now >= bot.nextClearanceCheckTime) {
            bot.cachedNeedsCrouch = NeedsCrouchForClearance(bridge, origin, wishDir, bot.entnum);
            bot.nextClearanceCheckTime = now + (bot.cachedNeedsCrouch ? 0.05f : 0.10f);
        }
        if (bot.cachedNeedsCrouch) {
            out.buttons |= BOT_BUTTON_CROUCH;
        }
    }

    /* 11. Low barrier step-over jump when clipped by minor obstacle */
    if (bot.self.on_ground && !targetRequiresCrouch && now >= bot.jumpCooldownUntil &&
        wishDir.Length2DSq() > 0.01f) {
        if (now >= bot.nextStepObstacleCheckTime) {
            bot.cachedLowObstacle = HasLowStepObstacleAhead(bridge, origin, wishDir, bot.entnum);
            bot.nextStepObstacleCheckTime = now + 0.10f;
        }
        if (bot.cachedLowObstacle) {
            out.buttons |= BOT_BUTTON_JUMP;
            bot.jumpCooldownUntil = now + 0.40f;
            bot.cachedLowObstacle = false;
        }
    }

    /* 12. Stuck detection & progressive recovery */
    if (speedScale > 0.3f && !bot.waitingForPlat && !bot.ridingPlat) {
        if (Dist2D(origin, bot.lastProgressPos) > 16.0f || std::fabs(origin.z - bot.lastProgressPos.z) > 18.0f) {
            bot.lastProgressPos = origin;
            bot.lastProgressTime = now;
            bot.stuckTime = 0.0f;
            bot.stuckRecoveryStep = 0;
        } else {
            bot.stuckTime = now - bot.lastProgressTime;
            if (bot.stuckTime > 0.55f) {
                ++bot.stuckRecoveryStep;
                bot.lastProgressTime = now - 0.15f;
                if (bot.stuckRecoveryStep == 1) {
                    /* Lateral sidestep */
                    const float sign = (bot.rng.NextU32() & 1u) ? 1.0f : -1.0f;
                    bot.stuckLateralDir = Vec3{-wishDir.y * sign, wishDir.x * sign, 0.0f}.Normalized2D();
                    bot.stuckLateralUntil = now + 0.45f;
                } else if (bot.stuckRecoveryStep == 2) {
                    /* Jump + opposite sidestep */
                    out.buttons |= BOT_BUTTON_JUMP;
                    bot.jumpCooldownUntil = now + 0.35f;
                    bot.stuckLateralDir = -bot.stuckLateralDir;
                    bot.stuckLateralUntil = now + 0.45f;
                } else {
                    /* Replan path cleanly */
                    bot.path.Clear();
                    bot.waypointIdx = 0;
                    bot.stuckRecoveryStep = 0;
                    out.requestReplan = true;
                }
            }
        }
    }
    if (now < bot.stuckLateralUntil && bot.stuckLateralDir.Length2DSq() > 0.01f) {
        wishDir = bot.stuckLateralDir;
    }

    /* 13. Momentum-aware fall-damage & lava/void guard */
    /* Fast path: when walking cleanly along a validated inland (non-rim) nav corridor
     * without combat-strafe / dodge / stuck-lateral deviation, skip redundant fall traces. */
    const bool dodgingOrStrafing = (now < bot.dodgeUntilTime) ||
                                   (now < bot.stuckLateralUntil) ||
                                   hasCombatStrafeCenter;
    bool inlandCorridorSafe = false;
    if (targetPolyInlandSafe && !dodgingOrStrafing && !activePortal &&
        bot.path.Valid() && bot.waypointIdx < bot.path.waypoints.size() &&
        dist2D > 24.0f && vel.Length2D() <= kMaxRunSpeed + 40.0f) {
        if (bot.waypointIdx > 0) {
            const int32_t prevNode = bot.path.waypoints[bot.waypointIdx - 1].node;
            if (prevNode >= 0 && prevNode < graph.GroundNodeCount()) {
                const NavPoly &prevPoly = graph.Ground().polys[static_cast<size_t>(prevNode)];
                inlandCorridorSafe = (prevPoly.rimPenalty < 0.01f) &&
                                     ((prevPoly.flags & (kPolyFlagRim | kPolyFlagLava | kPolyFlagSlime | kPolyFlagWater)) == 0);
            }
        }
    }

    if (bot.self.on_ground && wishDir.Length2DSq() > 0.01f &&
        !bypassFallGuard && !inlandCorridorSafe &&
        bot.goalType != BotGoalType::EmergencyEscape &&
        !IsStepSafeFromFallAndHazard(bridge, bot.self, wishDir, gravity, noFalling, intentionalDrop)) {
        /* Try steering along left/right tangent before actively counter-braking */
        const Vec3 left{-wishDir.y, wishDir.x, 0.0f};
        const Vec3 right{wishDir.y, -wishDir.x, 0.0f};
        out.buttons &= static_cast<uint8_t>(~BOT_BUTTON_JUMP);
        if (IsStepSafeFromFallAndHazard(bridge, bot.self, left, gravity, noFalling, false)) {
            wishDir = left;
            bot.smoothMoveWorld = left;
        } else if (IsStepSafeFromFallAndHazard(bridge, bot.self, right, gravity, noFalling, false)) {
            wishDir = right;
            bot.smoothMoveWorld = right;
        } else {
            /* Actively counter-brake running momentum instead of sliding over lava/void lips */
            const float curSpeed = vel.Length2D();
            if (curSpeed > 35.0f) {
                wishDir = -vel.Normalized2D();
                speedScale = 0.85f;
                bot.smoothMoveWorld = wishDir;
            } else {
                wishDir = {};
                speedScale = 0.0f;
                bot.smoothMoveWorld = {};
            }
            if (bot.path.Valid()) {
                bot.path.Clear();
                bot.waypointIdx = 0;
                out.requestReplan = true;
            }
        }
    }

    projectWorldToCmd(wishDir, speedScale);
    return out;
}

} // namespace fntech2::bot
