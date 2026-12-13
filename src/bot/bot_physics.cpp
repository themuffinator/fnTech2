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

#include "bot_physics.hpp"

#include <algorithm>
#include <cmath>

namespace fntech2::bot {

namespace {

inline bot_trace_t TraceBox(const bot_world_bridge_t &bridge,
                            const Vec3 &start,
                            const Vec3 &mins,
                            const Vec3 &maxs,
                            const Vec3 &end,
                            int32_t passEntnum,
                            uint32_t mask) {
    if (!bridge.trace) {
        bot_trace_t tr{};
        tr.fraction = 1.0f;
        tr.entnum = -1;
        end.ToArray(tr.endpos);
        return tr;
    }
    float s[3], mn[3], mx[3], e[3];
    start.ToArray(s);
    mins.ToArray(mn);
    maxs.ToArray(mx);
    end.ToArray(e);
    return bridge.trace(bridge.user_data, s, mn, mx, e, passEntnum, mask);
}

inline uint32_t PointContentsAt(const bot_world_bridge_t &bridge, const Vec3 &p) {
    if (!bridge.point_contents) {
        return 0u;
    }
    float a[3];
    p.ToArray(a);
    return bridge.point_contents(bridge.user_data, a);
}

/* Convert navmesh foot position (Z = floor, possibly quantized by Recast ch) to
 * a collision-clear player origin resting cleanly above the true BSP floor. */
inline Vec3 FootToPlayerOrigin(const bot_world_bridge_t &bridge, const Vec3 &foot) {
    const Vec3 probeTop{foot.x, foot.y, foot.z - kPlayerMinsZ + 12.0f};
    const Vec3 probeBot{foot.x, foot.y, foot.z - kPlayerMinsZ - 8.0f};
    const bot_trace_t tr = TraceBox(bridge, probeTop, kPlayerMins, kPlayerStandMaxs,
                                    probeBot, -1, BOT_MASK_DEADSOLID);
    if (!tr.startsolid && !tr.allsolid && tr.fraction < 1.0f) {
        return Vec3{tr.endpos[0], tr.endpos[1], tr.endpos[2] + 1.0f};
    }
    return {foot.x, foot.y, foot.z - kPlayerMinsZ + 4.0f};
}

inline Vec3 PlayerOriginToFoot(const Vec3 &origin) {
    return {origin.x, origin.y, origin.z + kPlayerMinsZ};
}

} // namespace

int32_t PredictFallDamage(float impactSpeedZ, uint8_t waterLevel, bool noFallingFlag) {
    if (noFallingFlag || waterLevel >= 3) {
        return 0;
    }
    float delta = impactSpeedZ * impactSpeedZ * 0.0001f;
    if (waterLevel == 2) {
        delta *= 0.25f;
    } else if (waterLevel == 1) {
        delta *= 0.5f;
    }
    if (delta <= 30.0f) {
        return 0;
    }
    int32_t dmg = static_cast<int32_t>((delta - 30.0f) * 0.5f);
    return dmg < 1 ? 1 : dmg;
}

float PredictDropImpactSpeedZ(float dropHeight, float initialVz, float gravity) {
    if (dropHeight <= 0.0f) {
        return std::max(0.0f, -initialVz);
    }
    const float v0Sq = initialVz * initialVz;
    const float g = (gravity > 1.0f) ? gravity : kDefaultGravity;
    return std::sqrt(std::max(0.0f, v0Sq + 2.0f * g * dropHeight));
}

bool SampleLandingFloor(const bot_world_bridge_t &bridge,
                        const Vec3 &origin,
                        const Vec3 &velocity,
                        float gravity,
                        int32_t passEntnum,
                        Vec3 *outLanding,
                        float *outImpactSpeedZ,
                        uint32_t *outLandingContents) {
    const float g = (gravity > 1.0f) ? gravity : kDefaultGravity;
    constexpr float dt = 0.05f;
    constexpr int kMaxSteps = 60; /* 3.0 seconds max free-fall probe */

    Vec3 pos = origin;
    Vec3 vel = velocity;

    for (int step = 0; step < kMaxSteps; ++step) {
        vel.z -= g * dt;
        const Vec3 next = pos + vel * dt;

        const bot_trace_t tr = TraceBox(bridge, pos, kPlayerMins, kPlayerStandMaxs,
                                        next, passEntnum, BOT_MASK_DEADSOLID);
        if (tr.startsolid || tr.allsolid) {
            return false;
        }
        const Vec3 hitPos{tr.endpos};
        const uint32_t contents = PointContentsAt(bridge, PlayerOriginToFoot(hitPos) + Vec3{0.0f, 0.0f, 4.0f});
        if (contents & BOT_MASK_WATER) {
            if (outLanding) *outLanding = PlayerOriginToFoot(hitPos);
            if (outImpactSpeedZ) *outImpactSpeedZ = std::fabs(vel.z);
            if (outLandingContents) *outLandingContents = contents;
            return true;
        }
        if (tr.fraction < 1.0f) {
            if (tr.plane_normal[2] >= kMinStepNormal) {
                if (outLanding) *outLanding = PlayerOriginToFoot(hitPos);
                if (outImpactSpeedZ) *outImpactSpeedZ = std::fabs(vel.z);
                if (outLandingContents) *outLandingContents = PointContentsAt(bridge, PlayerOriginToFoot(hitPos) + Vec3{0.0f, 0.0f, 2.0f});
                return true;
            }
            /* Deflect off vertical wall and keep falling */
            const Vec3 n{tr.plane_normal};
            const float vn = vel.Dot(n);
            if (vn < 0.0f) {
                vel -= n * vn;
            }
            pos = hitPos;
        } else {
            pos = next;
        }
    }
    return false;
}

TrajectoryProof ProveDropLink(const bot_world_bridge_t &bridge,
                              const Vec3 &fromGround,
                              const Vec3 &toGround,
                              float maxDropHeight,
                              float gravity) {
    TrajectoryProof proof{};
    const float drop = fromGround.z - toGround.z;
    if (drop <= kStepSize || drop > maxDropHeight) {
        return proof;
    }

    const Vec3 delta2D{toGround.x - fromGround.x, toGround.y - fromGround.y, 0.0f};
    const float horizDist = delta2D.Length2D();
    if (horizDist < 4.0f || horizDist > 280.0f) {
        return proof;
    }

    const float g = (gravity > 1.0f) ? gravity : kDefaultGravity;
    const float fallTime = std::sqrt(2.0f * drop / g);
    if (fallTime <= 0.05f) {
        return proof;
    }

    const float reqSpeed = horizDist / fallTime;
    if (reqSpeed > kMaxRunSpeed * 0.95f) {
        return proof;
    }

    /* Walk horizontally off the takeoff lip (sliding on takeoff floor just like Q2
     * PM_StepSlideMove), then step the ballistic free-fall arc to landing. */
    const Vec3 dir2D = delta2D / horizDist;
    const Vec3 startOrg = FootToPlayerOrigin(bridge, fromGround);
    const Vec3 goalOrg = FootToPlayerOrigin(bridge, toGround);
    const float launchSpeed = Clamp(reqSpeed, 140.0f, kMaxRunSpeed * 0.95f);

    Vec3 pos = startOrg;
    Vec3 vel = dir2D * launchSpeed;
    constexpr float dt = 0.025f; /* 40 Hz exact tick */
    const int maxSteps = std::min(140, static_cast<int>((fallTime + 0.8f) / dt));
    bool leftTakeoffDeck = false;
    bool landed = false;
    float elapsed = 0.0f;

    for (int i = 0; i < maxSteps; ++i) {
        vel.z -= g * dt;
        const Vec3 next = pos + vel * dt;
        const bot_trace_t tr = TraceBox(bridge, pos, kPlayerMins, kPlayerStandMaxs,
                                        next, -1, BOT_MASK_DEADSOLID);
        if (tr.startsolid || tr.allsolid) {
            return proof;
        }
        const Vec3 hit{tr.endpos};
        const uint32_t c = PointContentsAt(bridge, PlayerOriginToFoot(hit) + Vec3{0.0f, 0.0f, 4.0f});
        if (c & BOT_MASK_HAZARD) {
            return proof;
        }

        if (tr.fraction < 1.0f) {
            if (tr.plane_normal[2] >= kMinStepNormal) {
                const float hitFootZ = PlayerOriginToFoot(hit).z;
                /* Still walking across the takeoff deck lip before free-fall begins */
                if (!leftTakeoffDeck && std::fabs(hitFootZ - fromGround.z) <= kStepSize) {
                    vel.z = 0.0f;
                    const Vec3 slideNext = Vec3{hit.x, hit.y, hit.z + 0.5f} + dir2D * (launchSpeed * dt * (1.0f - tr.fraction));
                    const bot_trace_t slideTr = TraceBox(bridge, Vec3{hit.x, hit.y, hit.z + 0.5f},
                                                         kPlayerMins, kPlayerStandMaxs,
                                                         slideNext, -1, BOT_MASK_DEADSOLID);
                    if (slideTr.startsolid || slideTr.allsolid) {
                        return proof;
                    }
                    pos = Vec3{slideTr.endpos};
                    elapsed += dt;
                    continue;
                }
                pos = hit;
                elapsed += dt * tr.fraction;
                landed = true;
                break;
            }
            /* Hit a wall prematurely */
            return proof;
        }
        elapsed += dt;
        pos = next;
        if (PlayerOriginToFoot(pos).z < fromGround.z - kStepSize) {
            leftTakeoffDeck = true;
        }
        if (pos.z < goalOrg.z - 48.0f) {
            return proof;
        }
    }

    if (!landed || !leftTakeoffDeck) {
        return proof;
    }

    const Vec3 landedFoot = PlayerOriginToFoot(pos);
    if (Dist2D(landedFoot, toGround) > 64.0f || std::fabs(landedFoot.z - toGround.z) > 24.0f) {
        return proof;
    }

    const uint32_t endContents = PointContentsAt(bridge, landedFoot + Vec3{0.0f, 0.0f, 6.0f});
    const uint8_t wl = (endContents & BOT_CONTENTS_WATER) ? 2 : 0;

    proof.feasible = true;
    proof.kind = TrajectoryKind::WalkOffLedge;
    proof.takeoff = fromGround;
    proof.apex = fromGround + dir2D * (horizDist * 0.25f);
    proof.landing = landedFoot;
    proof.launchVel = dir2D * launchSpeed;
    proof.flightTime = elapsed;
    proof.dropHeight = drop;
    proof.jumpHeight = 0.0f;
    proof.predictedFallDamage = PredictFallDamage(std::fabs(vel.z), wl, false);
    return proof;
}

TrajectoryProof ProveJumpLink(const bot_world_bridge_t &bridge,
                              const Vec3 &fromGround,
                              const Vec3 &toGround,
                              float maxHorizontalSpeed,
                              float gravity) {
    TrajectoryProof proof{};
    const float g = (gravity > 1.0f) ? gravity : kDefaultGravity;
    const float dz = toGround.z - fromGround.z;

    /* Maximum vertical gain from a standard Q2 jump (vz=270, g=800 -> ~45.5u apex + 18u step = ~56u) */
    const float maxApexGain = (kJumpVelocity * kJumpVelocity) / (2.0f * g);
    if (dz > maxApexGain + kStepSize - 4.0f || dz < -360.0f) {
        return proof;
    }

    const Vec3 delta2D{toGround.x - fromGround.x, toGround.y - fromGround.y, 0.0f};
    const float horizDist = delta2D.Length2D();
    if (horizDist < 12.0f || horizDist > 360.0f) {
        return proof;
    }

    /* Solve jump flight time: z(t) = v0z*t - 0.5*g*t^2 = dz (take descending root) */
    const float targetDz = dz - 4.0f; /* small step-up tolerance on landing */
    const float disc = kJumpVelocity * kJumpVelocity - 2.0f * g * targetDz;
    if (disc < 0.0f) {
        return proof;
    }
    const float flightTime = (kJumpVelocity + std::sqrt(disc)) / g;
    if (flightTime <= 0.08f) {
        return proof;
    }

    const float reqSpeed = horizDist / flightTime;
    const float capSpeed = (maxHorizontalSpeed > 0.0f) ? maxHorizontalSpeed : kMaxRunSpeed;
    if (reqSpeed > capSpeed) {
        return proof;
    }

    const Vec3 dir2D = delta2D / horizDist;
    const float launchSpeed = Clamp(reqSpeed * 1.03f, 80.0f, capSpeed);

    Vec3 pos = FootToPlayerOrigin(bridge, fromGround);
    Vec3 vel = dir2D * launchSpeed;
    vel.z = kJumpVelocity;

    /* Check head clearance at takeoff */
    {
        const bot_trace_t headTr = TraceBox(bridge, pos, kPlayerMins, kPlayerStandMaxs,
                                            pos + Vec3{0.0f, 0.0f, 16.0f}, -1, BOT_MASK_DEADSOLID);
        if (headTr.startsolid || headTr.allsolid || headTr.fraction < 0.5f) {
            return proof;
        }
    }

    constexpr float dt = 0.025f;
    const int maxSteps = std::min(120, static_cast<int>((flightTime + 0.4f) / dt));
    Vec3 bestApex = fromGround;
    bool landed = false;
    const float abortZ = FootToPlayerOrigin(bridge, toGround).z - 48.0f;
    float elapsed = 0.0f;
    float peakZ = pos.z;

    for (int i = 0; i < maxSteps; ++i) {
        vel.z -= g * dt;
        const Vec3 next = pos + vel * dt;
        const bot_trace_t tr = TraceBox(bridge, pos, kPlayerMins, kPlayerStandMaxs,
                                        next, -1, BOT_MASK_DEADSOLID);
        if (tr.startsolid || tr.allsolid) {
            return proof;
        }

        const Vec3 hit{tr.endpos};
        if (hit.z > peakZ) {
            peakZ = hit.z;
            bestApex = PlayerOriginToFoot(hit);
        }

        const uint32_t c = PointContentsAt(bridge, PlayerOriginToFoot(hit) + Vec3{0.0f, 0.0f, 4.0f});
        if (c & BOT_MASK_HAZARD) {
            return proof;
        }

        elapsed += dt * tr.fraction;
        if (tr.fraction < 1.0f) {
            if (tr.plane_normal[2] >= kMinStepNormal && vel.z <= 0.0f) {
                pos = hit;
                landed = true;
                break;
            }
            /* Allow Q2 step-up onto landing ledge when near target height */
            if (vel.z <= 40.0f && Dist2D(PlayerOriginToFoot(hit), toGround) <= 44.0f) {
                const Vec3 stepUp = hit + Vec3{0.0f, 0.0f, kStepSize};
                const Vec3 stepFwd = stepUp + dir2D * 18.0f;
                const bot_trace_t upTr = TraceBox(bridge, hit, kPlayerMins, kPlayerStandMaxs,
                                                  stepUp, -1, BOT_MASK_DEADSOLID);
                if (!upTr.startsolid && upTr.fraction > 0.8f) {
                    const bot_trace_t fwdTr = TraceBox(bridge, Vec3{upTr.endpos}, kPlayerMins, kPlayerStandMaxs,
                                                       stepFwd, -1, BOT_MASK_DEADSOLID);
                    if (!fwdTr.startsolid && fwdTr.fraction > 0.5f) {
                        const Vec3 downStart{fwdTr.endpos};
                        const bot_trace_t dnTr = TraceBox(bridge, downStart, kPlayerMins, kPlayerStandMaxs,
                                                          downStart - Vec3{0.0f, 0.0f, kStepSize + 8.0f}, -1, BOT_MASK_DEADSOLID);
                        if (dnTr.fraction < 1.0f && dnTr.plane_normal[2] >= kMinStepNormal) {
                            pos = Vec3{dnTr.endpos};
                            landed = true;
                            break;
                        }
                    }
                }
            }
            return proof;
        }

        pos = next;
        if (pos.z < abortZ) {
            return proof;
        }
    }

    if (!landed) {
        return proof;
    }

    const Vec3 landedFoot = PlayerOriginToFoot(pos);
    if (Dist2D(landedFoot, toGround) > 44.0f || std::fabs(landedFoot.z - toGround.z) > 24.0f) {
        return proof;
    }

    const uint32_t endContents = PointContentsAt(bridge, landedFoot + Vec3{0.0f, 0.0f, 6.0f});
    const uint8_t wl = (endContents & BOT_CONTENTS_WATER) ? 2 : 0;

    proof.feasible = true;
    proof.kind = (dz > kStepSize) ? TrajectoryKind::BarrierJump : TrajectoryKind::LongJump;
    proof.takeoff = fromGround;
    proof.apex = bestApex;
    proof.landing = landedFoot;
    proof.launchVel = Vec3{dir2D.x * launchSpeed, dir2D.y * launchSpeed, kJumpVelocity};
    proof.flightTime = elapsed;
    proof.dropHeight = std::max(0.0f, fromGround.z - landedFoot.z);
    proof.jumpHeight = std::max(0.0f, landedFoot.z - fromGround.z);
    proof.predictedFallDamage = PredictFallDamage(std::fabs(vel.z), wl, false);
    proof.requiresStrafeJump = (launchSpeed > kMaxRunSpeed * 1.02f);
    return proof;
}

WaterExitProof ProveWaterJumpExit(const bot_world_bridge_t &bridge,
                                  const Vec3 &waterPos,
                                  const Vec3 &ledgeGround) {
    WaterExitProof proof{};
    const float dz = ledgeGround.z - waterPos.z;
    if (dz < -8.0f || dz > 56.0f) {
        return proof;
    }
    const Vec3 delta2D{ledgeGround.x - waterPos.x, ledgeGround.y - waterPos.y, 0.0f};
    const float dist2D = delta2D.Length2D();
    if (dist2D < 12.0f || dist2D > 96.0f) {
        return proof;
    }

    /* Confirm start is actually in non-hazardous water and surface is above or near it */
    const uint32_t startC = PointContentsAt(bridge, waterPos);
    if (!(startC & BOT_CONTENTS_WATER) || (startC & BOT_MASK_HAZARD)) {
        return proof;
    }

    const Vec3 dir2D = delta2D / dist2D;
    const Vec3 ledgeOrigin = FootToPlayerOrigin(bridge, ledgeGround);

    /* Confirm player hull fits cleanly at the ledge and above the water surface */
    const bot_trace_t ledgeFit = TraceBox(bridge, ledgeOrigin, kPlayerMins, kPlayerStandMaxs,
                                          ledgeOrigin, -1, BOT_MASK_DEADSOLID);
    if (ledgeFit.startsolid || ledgeFit.allsolid) {
        return proof;
    }

    /* Verify clear upward + forward path matching Q2 PM_CheckWaterJump (350 u/s upward burst) */
    const Vec3 riseStart{waterPos.x, waterPos.y, std::max(waterPos.z, ledgeOrigin.z - 28.0f)};
    const Vec3 riseTop{waterPos.x, waterPos.y, ledgeOrigin.z + 4.0f};
    const bot_trace_t riseTr = TraceBox(bridge, riseStart, kPlayerMins, kPlayerStandMaxs,
                                        riseTop, -1, BOT_MASK_DEADSOLID);
    if (riseTr.startsolid || riseTr.fraction < 0.85f) {
        return proof;
    }

    const bot_trace_t stepOver = TraceBox(bridge, Vec3{riseTr.endpos}, kPlayerMins, kPlayerStandMaxs,
                                          ledgeOrigin, -1, BOT_MASK_DEADSOLID);
    if (stepOver.startsolid || stepOver.fraction < 0.90f) {
        return proof;
    }

    proof.feasible = true;
    proof.waterPoint = waterPos;
    proof.ledgePoint = ledgeGround;
    proof.facingDir = dir2D;
    return proof;
}

Vec3 ComputeAirControlWishDir(const Vec3 &currentPos,
                              const Vec3 &currentVel,
                              const Vec3 &targetPos,
                              float airAccelerate) {
    const Vec3 toTarget = (targetPos - currentPos).Normalized2D();
    if (toTarget.Length2DSq() < 1e-6f) {
        return {};
    }
    const Vec3 vel2D{currentVel.x, currentVel.y, 0.0f};
    const float speed = vel2D.Length2D();
    if (speed < 30.0f || airAccelerate <= 0.0f) {
        return toTarget;
    }
    /* Bias wish direction to cancel lateral drift relative to target ray */
    const Vec3 velDir = vel2D / speed;
    const Vec3 lateral = velDir - toTarget * velDir.Dot(toTarget);
    return (toTarget - lateral * 0.65f).Normalized2D();
}

Vec3 ComputeStrafeJumpWishDir(const Vec3 &currentVel,
                              const Vec3 &goalDir2D,
                              float maxSpeed,
                              float accel,
                              float dt,
                              int strafeSign) {
    const Vec3 goal = goalDir2D.Normalized2D();
    const Vec3 vel2D{currentVel.x, currentVel.y, 0.0f};
    const float speed = vel2D.Length2D();
    if (speed < maxSpeed * 0.65f) {
        return goal;
    }

    /* Classic id Tech air-strafe optimal angle: cos(theta) = (maxSpeed - accel*maxSpeed*dt) / speed */
    const float desiredProj = std::max(0.0f, maxSpeed - accel * maxSpeed * dt);
    const float cosOpt = Clamp(desiredProj / speed, -0.95f, 0.95f);
    const float theta = std::acos(cosOpt);
    const float velYaw = std::atan2(vel2D.y, vel2D.x);
    const float sign = (strafeSign >= 0) ? 1.0f : -1.0f;
    const float optYaw = velYaw + sign * theta;
    const Vec3 strafeDir{std::cos(optYaw), std::sin(optYaw), 0.0f};

    /* Blend gently toward goal so bot stays on route corridor */
    return (strafeDir * 0.85f + goal * 0.15f).Normalized2D();
}

float ComputeScaledBrakeFactor(float distToStop, float currentSpeed, float stopRadius) {
    if (distToStop <= 0.0f || stopRadius <= 1e-3f) {
        return 0.0f;
    }
    const float brakingDist = (currentSpeed * currentSpeed) / (2.0f * kGroundFriction * kMaxRunSpeed + 1.0f);
    const float rampDist = std::max(stopRadius, brakingDist + stopRadius * 0.5f);
    return Clamp(distToStop / rampDist, 0.0f, 1.0f);
}

} // namespace fntech2::bot
