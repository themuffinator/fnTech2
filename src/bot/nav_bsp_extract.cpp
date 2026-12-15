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

#include "nav_bsp_extract.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace fntech2::bot {

namespace {

constexpr float kMaxWorldExtent = 16384.0f;
constexpr float kClipEpsilon = 0.05f;
constexpr int kMaxWindingVerts = 64;

struct Winding {
    Vec3 verts[kMaxWindingVerts]{};
    int  count = 0;
};

/* Build an oversized quad lying on plane (dot(p, normal) == dist) with CCW winding looking against normal */
void BuildBaseWinding(const Vec3 &normal, float dist, Winding &w) {
    Vec3 up{0.0f, 0.0f, 1.0f};
    if (std::fabs(normal.z) > 0.9f) {
        up = {1.0f, 0.0f, 0.0f};
    }
    const Vec3 right = up.Cross(normal).Normalized();
    const Vec3 forward = normal.Cross(right).Normalized();
    const Vec3 org = normal * dist;

    /* CCW when viewed from outside (+normal): (v1-v0) x (v2-v0) points along +normal */
    w.verts[0] = org - right * kMaxWorldExtent - forward * kMaxWorldExtent;
    w.verts[1] = org + right * kMaxWorldExtent - forward * kMaxWorldExtent;
    w.verts[2] = org + right * kMaxWorldExtent + forward * kMaxWorldExtent;
    w.verts[3] = org - right * kMaxWorldExtent + forward * kMaxWorldExtent;
    w.count = 4;
}

/* Clip winding to keep the half-space dot(p, normal) <= dist */
void ClipWinding(Winding &w, const Vec3 &normal, float dist) {
    if (w.count < 3) {
        w.count = 0;
        return;
    }

    float dists[kMaxWindingVerts + 1]{};
    int sides[kMaxWindingVerts + 1]{}; /* -1 inside, 0 on, +1 outside */
    int frontCount = 0;
    int backCount = 0;

    for (int i = 0; i < w.count; ++i) {
        const float d = w.verts[i].Dot(normal) - dist;
        dists[i] = d;
        if (d > kClipEpsilon) {
            sides[i] = 1;
            ++frontCount;
        } else if (d < -kClipEpsilon) {
            sides[i] = -1;
            ++backCount;
        } else {
            sides[i] = 0;
        }
    }
    dists[w.count] = dists[0];
    sides[w.count] = sides[0];

    if (frontCount == 0) {
        return; /* entirely inside */
    }
    if (backCount == 0) {
        w.count = 0; /* entirely outside */
        return;
    }

    Winding out{};
    for (int i = 0; i < w.count; ++i) {
        const Vec3 &p1 = w.verts[i];
        if (sides[i] <= 0 && out.count < kMaxWindingVerts) {
            out.verts[out.count++] = p1;
        }
        if (sides[i] == 0 || sides[i + 1] == 0 || sides[i] == sides[i + 1]) {
            continue;
        }
        const Vec3 &p2 = w.verts[(i + 1) % w.count];
        const float denom = dists[i] - dists[i + 1];
        const float frac = (std::fabs(denom) > 1e-6f) ? (dists[i] / denom) : 0.5f;
        const Vec3 mid = p1 + (p2 - p1) * Clamp(frac, 0.0f, 1.0f);
        if (out.count < kMaxWindingVerts) {
            out.verts[out.count++] = mid;
        }
    }
    w = out;
}

bool ParseQuotedToken(const char **cursor, std::string &out) {
    const char *p = *cursor;
    out.clear();
    while (*p) {
        while (*p && std::isspace(static_cast<unsigned char>(*p))) {
            ++p;
        }
        if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n') ++p;
            continue;
        }
        break;
    }
    if (!*p) {
        *cursor = p;
        return false;
    }
    if (*p == '{' || *p == '}') {
        out.push_back(*p++);
        *cursor = p;
        return true;
    }
    if (*p == '"') {
        ++p;
        while (*p && *p != '"') {
            out.push_back(*p++);
        }
        if (*p == '"') {
            ++p;
        }
        *cursor = p;
        return true;
    }
    while (*p && !std::isspace(static_cast<unsigned char>(*p)) && *p != '{' && *p != '}') {
        out.push_back(*p++);
    }
    *cursor = p;
    return true;
}

Vec3 ParseVec3String(const std::string &s) {
    Vec3 v{};
    const char *p = s.c_str();
    char *end = nullptr;
    v.x = std::strtof(p, &end);
    if (end && *end) {
        p = end;
        v.y = std::strtof(p, &end);
        if (end && *end) {
            p = end;
            v.z = std::strtof(p, &end);
        }
    }
    return v;
}

bool EqualsNoCase(const std::string &a, const char *b) {
    size_t i = 0;
    for (; i < a.size() && b[i]; ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return i == a.size() && b[i] == '\0';
}

} // namespace

void ParseBspEntities(const char *entityString, std::vector<MapEntityRecord> &outEntities) {
    outEntities.clear();
    if (!entityString || !*entityString) {
        return;
    }

    const char *p = entityString;
    std::string tok;
    while (ParseQuotedToken(&p, tok)) {
        if (tok != "{") {
            continue;
        }
        MapEntityRecord rec{};
        std::string key, val;
        while (ParseQuotedToken(&p, key)) {
            if (key == "}") {
                break;
            }
            if (!ParseQuotedToken(&p, val)) {
                break;
            }
            if (EqualsNoCase(key, "classname")) {
                rec.classname = val;
            } else if (EqualsNoCase(key, "target")) {
                rec.target = val;
            } else if (EqualsNoCase(key, "targetname")) {
                rec.targetname = val;
            } else if (EqualsNoCase(key, "origin")) {
                rec.origin = ParseVec3String(val);
                rec.hasOrigin = true;
            } else if (EqualsNoCase(key, "angles")) {
                rec.angles = ParseVec3String(val);
            } else if (EqualsNoCase(key, "angle")) {
                rec.angle = std::strtof(val.c_str(), nullptr);
                rec.angles.y = rec.angle;
            } else if (EqualsNoCase(key, "model") && val.size() >= 2 && val[0] == '*') {
                rec.modelIndex = std::atoi(val.c_str() + 1);
            } else if (EqualsNoCase(key, "spawnflags")) {
                rec.spawnflags = static_cast<uint32_t>(std::strtoul(val.c_str(), nullptr, 10));
            } else if (EqualsNoCase(key, "speed")) {
                rec.speed = std::strtof(val.c_str(), nullptr);
            } else if (EqualsNoCase(key, "height")) {
                rec.height = std::strtof(val.c_str(), nullptr);
            } else if (EqualsNoCase(key, "lip")) {
                rec.lip = std::strtof(val.c_str(), nullptr);
            } else if (EqualsNoCase(key, "dmg")) {
                rec.dmg = std::strtof(val.c_str(), nullptr);
            }
        }
        if (!rec.classname.empty()) {
            outEntities.push_back(std::move(rec));
        }
    }
}

uint64_t ComputeBspGeometryHash(const bot_bsp_world_view_t &world) {
    if (!world.brushes || !world.sides || world.num_brushes == 0 || world.num_sides == 0) {
        return 0ULL;
    }
    Hash64 hasher;
    hasher.MixU32(0x464E4E31u); /* "FNN1" schema version */
    hasher.MixU32(world.checksum);
    hasher.MixU32(world.num_brushes);
    hasher.MixU32(world.num_sides);
    hasher.MixU32(world.num_submodels);
    if (world.entity_string) {
        hasher.MixBytes(world.entity_string, std::strlen(world.entity_string));
    }

    constexpr uint32_t kSolidMask = BOT_CONTENTS_SOLID | BOT_CONTENTS_WINDOW |
                                    BOT_CONTENTS_PLAYERCLIP | BOT_CONTENTS_MONSTERCLIP;
    for (uint32_t bi = 0; bi < world.num_brushes; ++bi) {
        const bot_bsp_brush_t &brush = world.brushes[bi];
        if (brush.model_index != 0) {
            continue;
        }
        if (brush.num_sides < 4 || brush.first_side > world.num_sides ||
            brush.num_sides > world.num_sides - brush.first_side) {
            continue;
        }
        if (brush.contents & BOT_CONTENTS_AREAPORTAL) {
            continue;
        }
        const bool isSolid  = (brush.contents & kSolidMask) != 0;
        const bool isWater  = (brush.contents & BOT_CONTENTS_WATER) != 0;
        const bool isSlime  = (brush.contents & BOT_CONTENTS_SLIME) != 0;
        const bool isLava   = (brush.contents & BOT_CONTENTS_LAVA) != 0;
        const bool isLadder = (brush.contents & BOT_CONTENTS_LADDER) != 0;
        if (!isSolid && !isWater && !isSlime && !isLava && !isLadder) {
            continue;
        }
        hasher.MixU32(brush.contents);
        hasher.MixU32(brush.num_sides);
    }
    return hasher.value;
}

bool ExtractBspCollisionGeometry(const bot_bsp_world_view_t &world,
                                 ExtractedBspGeometry &outGeom) {
    outGeom = {};
    if (!world.brushes || !world.sides || world.num_brushes == 0 || world.num_sides == 0) {
        return false;
    }

    outGeom.worldMins = Vec3{world.world_mins};
    outGeom.worldMaxs = Vec3{world.world_maxs};

    if (world.submodels && world.num_submodels > 0) {
        outGeom.submodels.assign(world.submodels, world.submodels + world.num_submodels);
    }

    ParseBspEntities(world.entity_string, outGeom.entities);

    const uint64_t geomHash = ComputeBspGeometryHash(world);

    outGeom.rcVerts.reserve(static_cast<size_t>(world.num_brushes) * 24u);
    outGeom.rcTris.reserve(static_cast<size_t>(world.num_brushes) * 36u);

    constexpr uint32_t kSolidMask = BOT_CONTENTS_SOLID | BOT_CONTENTS_WINDOW |
                                    BOT_CONTENTS_PLAYERCLIP | BOT_CONTENTS_MONSTERCLIP;

    bool hasBounds = false;
    Vec3 q2Min{1e30f, 1e30f, 1e30f};
    Vec3 q2Max{-1e30f, -1e30f, -1e30f};

    for (uint32_t bi = 0; bi < world.num_brushes; ++bi) {
        const bot_bsp_brush_t &brush = world.brushes[bi];
        if (brush.model_index != 0) {
            continue; /* skip movable inline submodels (*1..*N); doors/plats handled as portals */
        }
        if (brush.num_sides < 4 || brush.first_side > world.num_sides ||
            brush.num_sides > world.num_sides - brush.first_side) {
            continue;
        }
        if (brush.contents & BOT_CONTENTS_AREAPORTAL) {
            continue;
        }

        const bool isSolid = (brush.contents & kSolidMask) != 0;
        const bool isWater = (brush.contents & BOT_CONTENTS_WATER) != 0;
        const bool isSlime = (brush.contents & BOT_CONTENTS_SLIME) != 0;
        const bool isLava  = (brush.contents & BOT_CONTENTS_LAVA) != 0;
        const bool isLadder = (brush.contents & BOT_CONTENTS_LADDER) != 0;

        if (!isSolid && !isWater && !isSlime && !isLava && !isLadder) {
            continue;
        }

        Vec3 bMin{1e30f, 1e30f, 1e30f};
        Vec3 bMax{-1e30f, -1e30f, -1e30f};
        bool brushHasVerts = false;
        Vec3 bestLadderNormal{};
        float bestLadderArea = 0.0f;

        for (uint32_t si = 0; si < brush.num_sides; ++si) {
            const bot_bsp_brushside_t &side = world.sides[brush.first_side + si];
            const Vec3 n{side.normal};
            if (n.LengthSq() < 0.25f) {
                continue;
            }

            Winding w{};
            BuildBaseWinding(n, side.dist, w);

            for (uint32_t sj = 0; sj < brush.num_sides; ++sj) {
                if (sj == si) {
                    continue;
                }
                const bot_bsp_brushside_t &clipSide = world.sides[brush.first_side + sj];
                const Vec3 cn{clipSide.normal};
                if (cn.LengthSq() < 0.25f) {
                    continue;
                }
                ClipWinding(w, cn, clipSide.dist);
                if (w.count < 3) {
                    break;
                }
            }

            if (w.count < 3) {
                continue;
            }

            for (int vi = 0; vi < w.count; ++vi) {
                bMin.x = std::min(bMin.x, w.verts[vi].x);
                bMin.y = std::min(bMin.y, w.verts[vi].y);
                bMin.z = std::min(bMin.z, w.verts[vi].z);
                bMax.x = std::max(bMax.x, w.verts[vi].x);
                bMax.y = std::max(bMax.y, w.verts[vi].y);
                bMax.z = std::max(bMax.z, w.verts[vi].z);
                brushHasVerts = true;
            }

            if (isLadder && std::fabs(n.z) < 0.35f) {
                /* Track largest vertical face normal for ladder climb orientation */
                float area = 0.0f;
                for (int vi = 1; vi + 1 < w.count; ++vi) {
                    area += (w.verts[vi] - w.verts[0]).Cross(w.verts[vi + 1] - w.verts[0]).Length() * 0.5f;
                }
                if (area > bestLadderArea) {
                    bestLadderArea = area;
                    bestLadderNormal = n;
                }
            }

            if (!isSolid) {
                continue;
            }
            /* Skip pure sky faces so bots never consider skybox ceilings walkable */
            if (side.surf_flags & BOT_SURF_SKY) {
                continue;
            }

            const int baseVertIdx = static_cast<int>(outGeom.rcVerts.size() / 3u);
            for (int vi = 0; vi < w.count; ++vi) {
                float rc[3];
                Q2ToRecast(w.verts[vi], rc);
                outGeom.rcVerts.push_back(rc[0]);
                outGeom.rcVerts.push_back(rc[1]);
                outGeom.rcVerts.push_back(rc[2]);

                q2Min.x = std::min(q2Min.x, w.verts[vi].x);
                q2Min.y = std::min(q2Min.y, w.verts[vi].y);
                q2Min.z = std::min(q2Min.z, w.verts[vi].z);
                q2Max.x = std::max(q2Max.x, w.verts[vi].x);
                q2Max.y = std::max(q2Max.y, w.verts[vi].y);
                q2Max.z = std::max(q2Max.z, w.verts[vi].z);
                hasBounds = true;
            }
            for (int vi = 1; vi + 1 < w.count; ++vi) {
                outGeom.rcTris.push_back(baseVertIdx);
                outGeom.rcTris.push_back(baseVertIdx + vi);
                outGeom.rcTris.push_back(baseVertIdx + vi + 1);
            }
        }

        if (brushHasVerts) {
            ExtractedBrushVolume vol{};
            vol.mins = bMin;
            vol.maxs = bMax;
            vol.contents = brush.contents;
            vol.primaryNormal = bestLadderNormal;
            if (isLava) {
                outGeom.lavaVolumes.push_back(vol);
            } else if (isSlime) {
                outGeom.slimeVolumes.push_back(vol);
            } else if (isWater) {
                outGeom.waterVolumes.push_back(vol);
            }
            if (isLadder) {
                outGeom.ladderVolumes.push_back(vol);
            }
        }
    }

    if (!hasBounds || outGeom.rcTris.empty()) {
        return false;
    }

    /* Convert world bounds to Recast space (note Y<->Z flip negates Q2 Y -> Recast Z) */
    outGeom.rcBMin[0] = q2Min.x;
    outGeom.rcBMin[1] = q2Min.z;
    outGeom.rcBMin[2] = -q2Max.y;
    outGeom.rcBMax[0] = q2Max.x;
    outGeom.rcBMax[1] = q2Max.z;
    outGeom.rcBMax[2] = -q2Min.y;

    outGeom.geometryHash = geomHash;
    return true;
}

} // namespace fntech2::bot
