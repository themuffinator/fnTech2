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

#include <cstdint>
#include <string>
#include <vector>

namespace fntech2::bot {

/* Coordinate transform between Q2 (Z-up) and Recast (Y-up), determinant = +1 (winding-preserving) */
inline void Q2ToRecast(const Vec3 &q2, float out[3]) {
    out[0] = q2.x;
    out[1] = q2.z;
    out[2] = -q2.y;
}

inline Vec3 RecastToQ2(const float rc[3]) {
    return {rc[0], -rc[2], rc[1]};
}

enum class NavHull : uint8_t {
    Player = 0,
    MediumMonster = 1,
    LargeMonster = 2,
    Count = 3
};

enum NavPolyFlags : uint16_t {
    kPolyFlagNone       = 0,
    kPolyFlagWalk       = 1u << 0,
    kPolyFlagCrouch     = 1u << 1,
    kPolyFlagWater      = 1u << 2,
    kPolyFlagSlime      = 1u << 3,
    kPolyFlagLava       = 1u << 4,
    kPolyFlagRim        = 1u << 5,
    kPolyFlagDoorway    = 1u << 6
};

enum class PortalType : uint8_t {
    Walk = 0,
    WalkOffLedge,
    BarrierJump,
    LongJump,
    Door,
    Plat,
    Teleport,
    Ladder,
    Pusher,
    WaterEntry,
    WaterExit
};

enum PortalFlags : uint16_t {
    kPortalFlagNone         = 0,
    kPortalFlagOneWay       = 1u << 0,
    kPortalFlagKeyedDoor    = 1u << 1,
    kPortalFlagButtonDoor   = 1u << 2,
    kPortalFlagShootDoor    = 1u << 3,
    kPortalFlagStrafeJump   = 1u << 4,
    kPortalFlagDisabled     = 1u << 5,
    kPortalFlagBidirectional= 1u << 6
};

/* Unified node index across Ground polys [0..groundCount) and Volume cells [groundCount..total) */
inline constexpr int32_t kInvalidNode = -1;

struct NavPolyNeighbor {
    int32_t targetPoly = kInvalidNode;
    Vec3    edgeLeft{};
    Vec3    edgeRight{};
    Vec3    portalMid{};
    float   cost = 0.0f;
};

struct NavPoly {
    static constexpr uint32_t kMaxVerts = 6;

    Vec3     center{};
    Vec3     mins{};
    Vec3     maxs{};
    Vec3     verts[kMaxVerts]{};
    uint8_t  vertCount = 0;
    uint8_t  rimEdgeMask = 0; /* bit i = edge i->(i+1)%vertCount overhangs a pit/hazard */
    uint16_t flags = kPolyFlagWalk;
    float    rimPenalty = 0.0f; /* inland-preference multiplier added to traversal cost */
    uint32_t firstNeighbor = 0;
    uint16_t neighborCount = 0;
    uint32_t firstPortal = 0;
    uint16_t portalCount = 0;
};

struct NavPortal {
    int32_t     fromNode = kInvalidNode;
    int32_t     toNode = kInvalidNode;
    PortalType  type = PortalType::Walk;
    uint16_t    flags = kPortalFlagNone;
    Vec3        start{};
    Vec3        apex{};
    Vec3        end{};
    Vec3        normal{};      /* ladder climb face normal / push direction */
    float       cost = 0.0f;
    float       dropHeight = 0.0f;
    float       jumpHeight = 0.0f;
    int32_t     modelIndex = 0; /* BSP inline submodel index (*N) if entity-backed */
    int32_t     entnum = -1;    /* live bound edict number (door/plat/trigger/button) */
    int32_t     triggerEntnum = -1; /* linked func_button / trigger edict if button-gated */
    Vec3        entityMins{};
    Vec3        entityMaxs{};
    char        targetName[48]{};
};

struct NavVolumeCell {
    Vec3        center{};
    float       halfSize = 24.0f;
    uint32_t    contents = 0; /* BOT_CONTENTS_WATER or 0 (open air) */
    bool        isSurface = false;
    uint32_t    firstNeighbor = 0;
    uint16_t    neighborCount = 0;
    uint32_t    firstPortal = 0;
    uint16_t    portalCount = 0;
};

struct NavVolumeEdge {
    int32_t     targetNode = kInvalidNode; /* unified node ID */
    float       cost = 0.0f;
};

struct NavWaypoint {
    Vec3        pos{};
    int32_t     node = kInvalidNode;
    int32_t     portalIndex = -1; /* >=0 if entering this waypoint uses NavPortal[portalIndex] */
    PortalType  linkType = PortalType::Walk;
    bool        inVolume = false;
};

struct NavPathResult {
    bot_path_return_t       returnCode = BOT_PATH_NO_NAV_AVAILABLE;
    float                   totalCost = 0.0f;
    std::vector<NavWaypoint> waypoints;

    bool Valid() const {
        return returnCode < BOT_PATH_START_ERRORS && !waypoints.empty();
    }

    void Clear() {
        returnCode = BOT_PATH_NO_NAV_AVAILABLE;
        totalCost = 0.0f;
        waypoints.clear();
    }
};

struct NavCostCandidate {
    int32_t node = kInvalidNode;
    float   weight = 0.0f;     /* desirability numerator */
    float   extraCost = 64.0f; /* smoothing/base denominator floor */
    int32_t userTag = -1;
};

struct NavCandidateResult {
    int32_t candidateIndex = -1;
    int32_t userTag = -1;
    int32_t node = kInvalidNode;
    float   routeCost = 0.0f;
    float   score = 0.0f;
};

struct MapEntityRecord {
    std::string classname;
    std::string target;
    std::string targetname;
    Vec3        origin{};
    Vec3        angles{};
    float       angle = 0.0f;
    int32_t     modelIndex = 0;
    uint32_t    spawnflags = 0;
    float       speed = 0.0f;
    float       height = 0.0f;
    float       lip = 0.0f;
    float       dmg = 0.0f;
    bool        hasOrigin = false;
};

} // namespace fntech2::bot
