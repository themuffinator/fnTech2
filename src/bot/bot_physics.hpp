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

#include "bot_math.hpp"
#include "server/bot_api.h"

namespace fntech2::bot {

enum class TrajectoryKind : uint8_t {
    None = 0,
    WalkOffLedge,
    BarrierJump,
    LongJump,
    WaterExit
};

struct TrajectoryProof {
    bool            feasible = false;
    TrajectoryKind  kind = TrajectoryKind::None;
    Vec3            takeoff{};
    Vec3            apex{};
    Vec3            landing{};
    Vec3            launchVel{};
    float           flightTime = 0.0f;
    float           dropHeight = 0.0f;
    float           jumpHeight = 0.0f;
    int32_t         predictedFallDamage = 0;
    bool            requiresStrafeJump = false;
};

struct WaterExitProof {
    bool    feasible = false;
    Vec3    waterPoint{};
    Vec3    ledgePoint{};
    Vec3    facingDir{};
};

/* Exact Quake II falling damage prediction (p_view.c P_FallingDamage) */
int32_t PredictFallDamage(float impactSpeedZ, uint8_t waterLevel, bool noFallingFlag);

/* Predict impact speed for a drop of deltaZ > 0 with initial vertical vel v0z */
float PredictDropImpactSpeedZ(float dropHeight, float initialVz, float gravity = kDefaultGravity);

/* Sample landing floor beneath a point along a parabolic drop/jump velocity */
bool SampleLandingFloor(const bot_world_bridge_t &bridge,
                        const Vec3 &origin,
                        const Vec3 &velocity,
                        float gravity,
                        int32_t passEntnum,
                        Vec3 *outLanding,
                        float *outImpactSpeedZ,
                        uint32_t *outLandingContents);

/* Prove walk-off-ledge drop from takeoff -> landing with player AABB sweep */
TrajectoryProof ProveDropLink(const bot_world_bridge_t &bridge,
                              const Vec3 &fromGround,
                              const Vec3 &toGround,
                              float maxDropHeight,
                              float gravity = kDefaultGravity);

/* Prove jump or barrier-jump arc from takeoff -> landing with exact Q2 AABB sweep */
TrajectoryProof ProveJumpLink(const bot_world_bridge_t &bridge,
                              const Vec3 &fromGround,
                              const Vec3 &toGround,
                              float maxHorizontalSpeed,
                              float gravity = kDefaultGravity);

/* Certify Q2 PM_CheckWaterJump exit from submerged point onto adjacent ledge */
WaterExitProof ProveWaterJumpExit(const bot_world_bridge_t &bridge,
                                  const Vec3 &waterPos,
                                  const Vec3 &ledgeGround);

/* Air-control steering wish direction toward desired landing point */
Vec3 ComputeAirControlWishDir(const Vec3 &currentPos,
                              const Vec3 &currentVel,
                              const Vec3 &targetPos,
                              float airAccelerate);

/* Optimal Q2 strafe-jump wish direction given current horizontal velocity & goal dir */
Vec3 ComputeStrafeJumpWishDir(const Vec3 &currentVel,
                              const Vec3 &goalDir2D,
                              float maxSpeed,
                              float accel,
                              float dt,
                              int strafeSign);

/* Scaled horizontal braking factor preventing reverse-accel oscillation off ledges */
float ComputeScaledBrakeFactor(float distToStop, float currentSpeed, float stopRadius);

} // namespace fntech2::bot
