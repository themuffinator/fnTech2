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
#include "nav_bsp_extract.hpp"
#include "nav_graph.hpp"
#include "nav_mesh.hpp"
#include "nav_query.hpp"
#include "nav_system.hpp"
#include "server/bot_api.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace fntech2::bot;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                      \
        }                                                                      \
    } while (0)

namespace {

struct SynthBox {
    Vec3     mins{};
    Vec3     maxs{};
    uint32_t contents = BOT_CONTENTS_SOLID;
    int32_t  modelIndex = 0;
};

struct SynthWorld {
    std::vector<SynthBox>               boxes;
    std::vector<bot_bsp_brush_t>        brushes;
    std::vector<bot_bsp_brushside_t>    sides;
    std::vector<bot_bsp_submodel_t>     submodels;
    std::string                         entityString;
    std::map<std::string, std::vector<uint8_t>> cacheFiles;

    void AddBox(const Vec3 &mn, const Vec3 &mx, uint32_t contents = BOT_CONTENTS_SOLID, int32_t modelIdx = 0) {
        boxes.push_back({mn, mx, contents, modelIdx});
    }

    void FinalizeBsp() {
        brushes.clear();
        sides.clear();
        Vec3 wmin{1e30f, 1e30f, 1e30f}, wmax{-1e30f, -1e30f, -1e30f};

        for (const SynthBox &b : boxes) {
            bot_bsp_brush_t br{};
            br.contents = b.contents;
            br.first_side = static_cast<uint32_t>(sides.size());
            br.num_sides = 6;
            br.model_index = b.modelIndex;
            brushes.push_back(br);

            auto pushPlane = [&](float nx, float ny, float nz, float d) {
                bot_bsp_brushside_t s{};
                s.normal[0] = nx; s.normal[1] = ny; s.normal[2] = nz;
                s.dist = d;
                s.surf_flags = 0;
                sides.push_back(s);
            };
            pushPlane( 1, 0, 0,  b.maxs.x);
            pushPlane(-1, 0, 0, -b.mins.x);
            pushPlane( 0, 1, 0,  b.maxs.y);
            pushPlane( 0,-1, 0, -b.mins.y);
            pushPlane( 0, 0, 1,  b.maxs.z);
            pushPlane( 0, 0,-1, -b.mins.z);

            wmin.x = std::min(wmin.x, b.mins.x);
            wmin.y = std::min(wmin.y, b.mins.y);
            wmin.z = std::min(wmin.z, b.mins.z);
            wmax.x = std::max(wmax.x, b.maxs.x);
            wmax.y = std::max(wmax.y, b.maxs.y);
            wmax.z = std::max(wmax.z, b.maxs.z);
        }

        if (submodels.empty()) {
            bot_bsp_submodel_t wm{};
            wmin.ToArray(wm.mins);
            wmax.ToArray(wm.maxs);
            submodels.push_back(wm);
        } else {
            wmin.ToArray(submodels[0].mins);
            wmax.ToArray(submodels[0].maxs);
        }
    }

    bot_trace_t Trace(const Vec3 &start, const Vec3 &mins, const Vec3 &maxs,
                      const Vec3 &end, uint32_t mask) const {
        bot_trace_t best{};
        best.fraction = 1.0f;
        best.entnum = -1;
        end.ToArray(best.endpos);

        const Vec3 dir = end - start;

        for (const SynthBox &b : boxes) {
            if (b.modelIndex != 0) continue;
            if ((b.contents & mask) == 0) continue;

            /* Minkowski sum: expand box by swept hull extents */
            const Vec3 eMin = b.mins - maxs;
            const Vec3 eMax = b.maxs - mins;

            const bool insideStart =
                start.x > eMin.x + 1e-4f && start.x < eMax.x - 1e-4f &&
                start.y > eMin.y + 1e-4f && start.y < eMax.y - 1e-4f &&
                start.z > eMin.z + 1e-4f && start.z < eMax.z - 1e-4f;
            if (insideStart) {
                best.startsolid = true;
                best.allsolid = true;
                best.fraction = 0.0f;
                start.ToArray(best.endpos);
                best.contents = b.contents;
                best.entnum = 0;
                return best;
            }

            float tEnter = -1e30f;
            float tExit = 1e30f;
            Vec3 hitNormal{};
            bool miss = false;

            for (int axis = 0; axis < 3; ++axis) {
                const float s = start[axis];
                const float d = dir[axis];
                const float mn = eMin[axis];
                const float mx = eMax[axis];
                if (std::fabs(d) < 1e-7f) {
                    if (s <= mn || s >= mx) {
                        miss = true;
                        break;
                    }
                } else {
                    float t0 = (mn - s) / d;
                    float t1 = (mx - s) / d;
                    float sign = -1.0f;
                    if (t0 > t1) {
                        std::swap(t0, t1);
                        sign = 1.0f;
                    }
                    if (t0 > tEnter) {
                        tEnter = t0;
                        hitNormal = {};
                        hitNormal[axis] = sign;
                    }
                    tExit = std::min(tExit, t1);
                }
            }

            if (miss || tEnter > tExit || tExit < 0.0f || tEnter > 1.0f) {
                continue;
            }
            if (tEnter < 0.0f) {
                continue;
            }
            const float frac = std::max(0.0f, tEnter - 1e-4f);
            if (frac < best.fraction) {
                best.fraction = frac;
                (start + dir * frac).ToArray(best.endpos);
                hitNormal.ToArray(best.plane_normal);
                best.contents = b.contents;
                best.entnum = 0;
            }
        }
        return best;
    }

    uint32_t PointContents(const Vec3 &p) const {
        uint32_t c = 0u;
        for (const SynthBox &b : boxes) {
            if (b.modelIndex != 0) continue;
            if (p.x >= b.mins.x && p.x <= b.maxs.x &&
                p.y >= b.mins.y && p.y <= b.maxs.y &&
                p.z >= b.mins.z && p.z <= b.maxs.z) {
                c |= b.contents;
            }
        }
        return c;
    }
};

bot_trace_t SynthTraceCb(void *ud, const float start[3], const float mins[3],
                         const float maxs[3], const float end[3],
                         int32_t /*pass*/, uint32_t mask) {
    const auto *w = static_cast<const SynthWorld *>(ud);
    return w->Trace(Vec3{start}, mins ? Vec3{mins} : Vec3{}, maxs ? Vec3{maxs} : Vec3{}, Vec3{end}, mask);
}

uint32_t SynthContentsCb(void *ud, const float p[3]) {
    const auto *w = static_cast<const SynthWorld *>(ud);
    return w->PointContents(Vec3{p});
}

bool SynthGetBspCb(void *ud, bot_bsp_world_view_t *out) {
    auto *w = static_cast<SynthWorld *>(ud);
    std::memset(out, 0, sizeof(*out));
    out->map_name = "synth_test";
    out->checksum = 0x12345678u;
    out->entity_string = w->entityString.c_str();
    out->num_brushes = static_cast<uint32_t>(w->brushes.size());
    out->brushes = w->brushes.data();
    out->num_sides = static_cast<uint32_t>(w->sides.size());
    out->sides = w->sides.data();
    out->num_submodels = static_cast<uint32_t>(w->submodels.size());
    out->submodels = w->submodels.data();
    std::memcpy(out->world_mins, w->submodels[0].mins, sizeof(out->world_mins));
    std::memcpy(out->world_maxs, w->submodels[0].maxs, sizeof(out->world_maxs));
    return true;
}

void *SynthReadCacheCb(void *ud, const char *rel, size_t *outSize) {
    auto *w = static_cast<SynthWorld *>(ud);
    auto it = w->cacheFiles.find(rel);
    if (it == w->cacheFiles.end()) return nullptr;
    void *copy = std::malloc(it->second.size());
    std::memcpy(copy, it->second.data(), it->second.size());
    *outSize = it->second.size();
    return copy;
}

bool SynthWriteCacheCb(void *ud, const char *rel, const void *data, size_t size) {
    auto *w = static_cast<SynthWorld *>(ud);
    const auto *p = static_cast<const uint8_t *>(data);
    w->cacheFiles[rel].assign(p, p + size);
    return true;
}

void SynthFreeFileCb(void * /*ud*/, void *buf) {
    std::free(buf);
}

bot_world_bridge_t MakeBridge(SynthWorld &w) {
    bot_world_bridge_t b{};
    b.user_data = &w;
    b.trace = SynthTraceCb;
    b.point_contents = SynthContentsCb;
    b.get_bsp_world = SynthGetBspCb;
    b.read_cache_file = SynthReadCacheCb;
    b.write_cache_file = SynthWriteCacheCb;
    b.free_fs_file = SynthFreeFileCb;
    return b;
}

} // namespace

static void TestFallDamagePhysics() {
    CHECK(PredictFallDamage(400.0f, 0, false) == 0);  /* delta = 16 <= 30 */
    CHECK(PredictFallDamage(540.0f, 0, false) == 0);  /* delta = 29.16 <= 30 */
    CHECK(PredictFallDamage(600.0f, 0, false) == 3);  /* delta = 36 -> (36-30)/2 = 3 */
    CHECK(PredictFallDamage(800.0f, 0, false) == 17); /* delta = 64 -> (64-30)/2 = 17 */
    CHECK(PredictFallDamage(800.0f, 3, false) == 0);  /* underwater */
    CHECK(PredictFallDamage(800.0f, 0, true) == 0);   /* DF_NO_FALLING */
}

static void TestBspNavMeshPortalsWccSccAndCache() {
    SynthWorld w;
    /* Upper deck: X in [0..320], Y in [0..256], top at Z = 128 (high one-way drop to lower deck) */
    w.AddBox({0, 0, 112}, {320, 256, 128}, BOT_CONTENTS_SOLID);
    /* Lower deck: X in [352..768], Y in [0..256], top at Z = 0 (drop = 128u, gap = 32u) */
    w.AddBox({352, 0, -16}, {768, 256, 0}, BOT_CONTENTS_SOLID);
    /* Isolated teleport destination island: X in [1000..1256], Y in [0..256], top at Z = 0 */
    w.AddBox({1000, 0, -16}, {1256, 256, 0}, BOT_CONTENTS_SOLID);
    /* Low ceiling over part of lower deck to create a crouch tunnel (clearance = 40u) */
    w.AddBox({560, 0, 40}, {640, 256, 128}, BOT_CONTENTS_SOLID);
    /* Water pool next to lower deck (Y in [-160..0], Z in [-96..0]) with floor at -96 */
    w.AddBox({352, -160, -112}, {608, 0, -96}, BOT_CONTENTS_SOLID);
    w.AddBox({352, -160, -96}, {608, 0, -12}, BOT_CONTENTS_WATER);

    w.entityString =
        "{\n"
        "\"classname\" \"trigger_teleport\"\n"
        "\"origin\" \"700 128 8\"\n"
        "\"target\" \"tp_island\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"info_teleport_destination\"\n"
        "\"targetname\" \"tp_island\"\n"
        "\"origin\" \"1128 128 24\"\n"
        "}\n";

    w.FinalizeBsp();
    bot_world_bridge_t bridge = MakeBridge(w);

    /* Lightweight cache-hit geometry hash must match full brush extraction bit-for-bit. */
    {
        bot_bsp_world_view_t worldView{};
        CHECK(SynthGetBspCb(&w, &worldView));
        ExtractedBspGeometry extracted;
        CHECK(ExtractBspCollisionGeometry(worldView, extracted));
        CHECK(ComputeBspGeometryHash(worldView) == extracted.geometryHash);
    }

    NavSystem nav;
    bot_nav_stats_t stats{};
    nav.OnMapLoad("synth_test", false, bridge, stats);

    CHECK(nav.IsReady(NavHull::Player));
    CHECK(stats.nav_ready);
    CHECK(!stats.nav_cache_hit);
    CHECK(stats.nav_ground_polys >= 3);
    CHECK(stats.nav_volume_cells > 0);
    CHECK(stats.nav_portals > 0);

    const NavGraph &g = nav.Graph(NavHull::Player);

    /* Check rim/overhang detection on upper deck edge */
    bool foundRimPoly = false;
    bool foundCrouchPoly = false;
    for (const NavPoly &p : g.Ground().polys) {
        if (p.flags & kPolyFlagRim) foundRimPoly = true;
        if (p.flags & kPolyFlagCrouch) foundCrouchPoly = true;
    }
    CHECK(foundRimPoly);
    CHECK(foundCrouchPoly);

    /* Check teleporter & water-exit portals were synthesized */
    bool foundTeleport = false;
    bool foundDrop = false;
    bool foundWaterExit = false;
    for (const NavPortal &p : g.Portals()) {
        if (p.type == PortalType::Teleport) foundTeleport = true;
        if (p.type == PortalType::WalkOffLedge) foundDrop = true;
        if (p.type == PortalType::WaterExit) foundWaterExit = true;
    }
    CHECK(foundTeleport);
    CHECK(foundDrop);
    CHECK(foundWaterExit);

    /* Test forward path across one-way drop + teleport: Upper(100,128,128) -> Island(1128,128,0) */
    bot_path_request_t req{};
    req.start[0] = 100.0f; req.start[1] = 128.0f; req.start[2] = 132.0f;
    req.goal[0]  = 1128.0f; req.goal[1] = 128.0f; req.goal[2]  = 4.0f;
    req.path_flags = BOT_PFLAG_WALK | BOT_PFLAG_WALK_OFF_LEDGE | BOT_PFLAG_LONG_JUMP;
    float pts[64][3]{};
    req.pos_array = pts;
    req.pos_capacity = 64;

    bot_path_info_t info{};
    CHECK(nav.GetPathToGoal(bridge, req, stats, info));
    CHECK(info.return_code < BOT_PATH_START_ERRORS);
    CHECK(info.num_path_points >= 2);

    /* Test REVERSE path Island -> Upper: MUST O(1) quick-reject via WCC/SCC with ZERO node expansions! */
    const uint64_t expandedBefore = stats.nodes_expanded;
    const uint64_t rejectsBefore = stats.quick_rejects;
    std::swap(req.start[0], req.goal[0]);
    std::swap(req.start[1], req.goal[1]);
    std::swap(req.start[2], req.goal[2]);
    CHECK(!nav.GetPathToGoal(bridge, req, stats, info));
    CHECK(info.return_code == BOT_PATH_NO_PATH_FOUND);
    CHECK(stats.quick_rejects == rejectsBefore + 1);
    CHECK(stats.nodes_expanded == expandedBefore);

    /* Test dropHeight constraint rejects 128u drop when dropHeight = 48u */
    std::swap(req.start[0], req.goal[0]);
    std::swap(req.start[1], req.goal[1]);
    std::swap(req.start[2], req.goal[2]);
    req.drop_height = 48.0f;
    req.path_flags = BOT_PFLAG_WALK | BOT_PFLAG_WALK_OFF_LEDGE;
    CHECK(!nav.GetPathToGoal(bridge, req, stats, info));

    /* Test ignoreNodeFlags (campaign compass raw path) */
    req.ignore_node_flags = true;
    CHECK(nav.GetPathToGoal(bridge, req, stats, info));
    CHECK(info.return_code == BOT_PATH_RAW_PATH_FOUND);

    /* Test disk cache reload (second map load must hit compressed .fnnav cache) */
    CHECK(!w.cacheFiles.empty());
    bot_nav_stats_t stats2{};
    nav.OnMapLoad("synth_test", false, bridge, stats2);
    CHECK(nav.IsReady(NavHull::Player));
    CHECK(stats2.nav_cache_hit);
    CHECK(stats2.nav_ground_polys == stats.nav_ground_polys);
    CHECK(stats2.nav_portals == stats.nav_portals);

    /* Corrupted, oversized, truncated, and hash-mismatched cache bytes must fail cleanly */
    NavGraph corruptTest;
    const uint8_t garbage[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    CHECK(!corruptTest.LoadFromBytes(garbage, sizeof(garbage), 0));

    const auto &goodBlob = w.cacheFiles.begin()->second;
    CHECK(goodBlob.size() > 16u);
    /* Truncated compressed stream */
    CHECK(!corruptTest.LoadFromBytes(goodBlob.data(), 8u, 0));
    CHECK(!corruptTest.LoadFromBytes(goodBlob.data(), goodBlob.size() / 2u, 0));
    CHECK(!corruptTest.LoadFromBytes(goodBlob.data(), goodBlob.size() - 1u, 0));
    /* Valid magic with >64 MiB claimed rawSize or 0 rawSize */
    std::vector<uint8_t> badRawSize = goodBlob;
    badRawSize[4] = 0xFF; badRawSize[5] = 0xFF; badRawSize[6] = 0xFF; badRawSize[7] = 0x7F;
    CHECK(!corruptTest.LoadFromBytes(badRawSize.data(), badRawSize.size(), 0));
    badRawSize[4] = 0; badRawSize[5] = 0; badRawSize[6] = 0; badRawSize[7] = 0;
    CHECK(!corruptTest.LoadFromBytes(badRawSize.data(), badRawSize.size(), 0));
    /* Wrong expected geometry hash */
    CHECK(!corruptTest.LoadFromBytes(goodBlob.data(), goodBlob.size(), 0xDEADBEEF12345678ULL));
}

static void TestCostFieldEarlyExitAndSafeStringPull() {
    SynthWorld w;
    /* L-shaped safe corridor around a central lava pit:
     *   West wing:  X in [0..160],   Y in [0..512], Z = 0
     *   South wing: X in [0..512],   Y in [0..160], Z = 0
     *   East wing:  X in [352..512], Y in [0..512], Z = 0
     *   Central pit (deep lava): X in [160..352], Y in [160..512], floor at -128 with lava to -16 */
    w.AddBox({0, 0, -16},   {160, 512, 0}, BOT_CONTENTS_SOLID);
    w.AddBox({0, 0, -16},   {512, 160, 0}, BOT_CONTENTS_SOLID);
    w.AddBox({352, 0, -16}, {512, 512, 0}, BOT_CONTENTS_SOLID);
    w.AddBox({160, 160, -144}, {352, 512, -128}, BOT_CONTENTS_SOLID);
    w.AddBox({160, 160, -128}, {352, 512, -16},  BOT_CONTENTS_LAVA);
    w.FinalizeBsp();

    bot_world_bridge_t bridge = MakeBridge(w);
    NavSystem nav;
    bot_nav_stats_t stats{};
    nav.OnMapLoad("lava_u_turn", false, bridge, stats);
    CHECK(nav.IsReady(NavHull::Player));

    /* Path from NW (80, 440, 4) to NE (432, 440, 4) MUST go around South wing and NEVER string-pull over the pit! */
    NavQueryFilter flt{};
    flt.pathFlags = BOT_PFLAG_WALK;
    NavPathResult res{};
    CHECK(nav.Query().FindPath(nav.Graph(), bridge, {80, 440, 4}, {432, 440, 4},
                               flt, 128.0f, 64.0f, 64.0f, 16.0f, &stats, res));
    CHECK(res.waypoints.size() >= 3);

    /* Verify NO waypoint segment crosses the lava pit X in [176..336], Y in [190..480] */
    for (size_t i = 0; i + 1 < res.waypoints.size(); ++i) {
        for (int s = 0; s <= 10; ++s) {
            const Vec3 p = Lerp(res.waypoints[i].pos, res.waypoints[i + 1].pos, static_cast<float>(s) * 0.1f);
            const bool overPit = (p.x > 180.0f && p.x < 332.0f && p.y > 190.0f && p.y < 480.0f);
            CHECK(!overPit);
        }
    }

    /* Single-source Dijkstra cost field with branch-and-bound early exit */
    const NavGraph &g = nav.Graph();
    const int32_t startNode = g.FindNearestNode({80, 440, 4}, 128.0f, 64.0f, 64.0f, BOT_PFLAG_WALK, false);
    const int32_t nearNode  = g.FindNearestNode({80, 260, 4}, 128.0f, 64.0f, 64.0f, BOT_PFLAG_WALK, false);
    const int32_t farNode   = g.FindNearestNode({432, 440, 4}, 128.0f, 64.0f, 64.0f, BOT_PFLAG_WALK, false);
    CHECK(startNode != kInvalidNode && nearNode != kInvalidNode && farNode != kInvalidNode);

    /* Near candidate has strong weight; far candidate has equal weight -> near wins & triggers early exit! */
    const NavCostCandidate cands[2] = {
        {nearNode, 100.0f, 64.0f, 101},
        {farNode,  100.0f, 64.0f, 202}
    };
    NavCandidateResult best{};
    const uint64_t fieldsBefore = stats.field_searches;
    CHECK(nav.Query().SelectBestCandidate(g, startNode, flt, cands, 2, 0.0f, &stats, best));
    CHECK(stats.field_searches == fieldsBefore + 1);
    CHECK(best.userTag == 101);
    CHECK(best.score > 0.0f);
}

static void TestSpatialGridScalingAndOverflowGuard() {
    PolySpatialGrid grid;

    /* 1. Large-coordinate map (> 32768u span): cellSize must scale up so far-edge
     *    polygons remain individually indexed and queryable. */
    std::vector<NavPoly> largePolys(2);
    largePolys[0].mins = {-25000.0f, -25000.0f, 0.0f};
    largePolys[0].maxs = {-24800.0f, -24800.0f, 16.0f};
    largePolys[1].mins = {24800.0f, 24800.0f, 0.0f};
    largePolys[1].maxs = {25000.0f, 25000.0f, 16.0f};
    CHECK(grid.Build(largePolys, 128.0f));
    std::vector<int32_t> hits;
    grid.QueryBox2D({24850.0f, 24850.0f, 0.0f}, {24950.0f, 24950.0f, 16.0f}, hits);
    CHECK(hits.size() == 1 && hits[0] == 1);

    /* 2. Inverted / non-finite polygon bounds must be rejected cleanly. */
    std::vector<NavPoly> badPolys(1);
    badPolys[0].mins = {100.0f, 0.0f, 0.0f};
    badPolys[0].maxs = {50.0f, 100.0f, 0.0f};
    CHECK(!grid.Build(badPolys, 128.0f));

    /* 3. Adversarial full-span overlapping polygons exceeding 16 Mi grid entries
     *    must fail cleanly without 32-bit overflow or unbounded allocation. */
    std::vector<NavPoly> hugePolys(300);
    for (NavPoly &p : hugePolys) {
        p.mins = {0.0f, 0.0f, 0.0f};
        p.maxs = {32640.0f, 32640.0f, 16.0f}; /* 256 x 256 = 65536 cells each -> 19.6M > 16M */
    }
    CHECK(!grid.Build(hugePolys, 128.0f));
}

int main() {
    TestFallDamagePhysics();
    TestBspNavMeshPortalsWccSccAndCache();
    TestCostFieldEarlyExitAndSafeStringPull();
    TestSpatialGridScalingAndOverflowGuard();
    std::printf("bot_nav_tests: ALL PASSED\n");
    return 0;
}
