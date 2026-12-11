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

#include "bot_core.hpp"
#include "bot_handles.hpp"
#include "bot_math.hpp"
#include "bot_profiler.hpp"
#include "server/bot_api.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace fntech2::bot;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                      \
        }                                                                      \
    } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(std::fabs((a) - (b)) <= (eps))

static void TestMathAndReflection() {
    CHECK_NEAR(AngleNormalize180(190.0f), -170.0f, 1e-4f);
    CHECK_NEAR(AngleNormalize180(-190.0f), 170.0f, 1e-4f);
    CHECK_NEAR(AngleDelta(10.0f, 350.0f), 20.0f, 1e-4f);
    CHECK_NEAR(AngleDelta(350.0f, 10.0f), -20.0f, 1e-4f);

    /* Reflected skill variance bounds [1.0, 5.0] */
    CHECK_NEAR(ReflectInRange(5.4f, 1.0f, 5.0f), 4.6f, 1e-4f);
    CHECK_NEAR(ReflectInRange(0.7f, 1.0f, 5.0f), 1.3f, 1e-4f);
    CHECK_NEAR(ReflectInRange(3.25f, 1.0f, 5.0f), 3.25f, 1e-4f);

    Vec3 fwd{}, right{}, up{};
    AngleVectors({0.0f, 90.0f, 0.0f}, &fwd, &right, &up);
    CHECK_NEAR(fwd.x, 0.0f, 1e-4f);
    CHECK_NEAR(fwd.y, 1.0f, 1e-4f);
    CHECK_NEAR(fwd.z, 0.0f, 1e-4f);

    const Vec3 ang = VectorToAngles({1.0f, 1.0f, 0.0f});
    CHECK_NEAR(ang.y, 45.0f, 1e-3f);
    CHECK_NEAR(ang.x, 0.0f, 1e-3f);
}

static void TestHandlesAndEdictRegistry() {
    HandlePool<int, BotHandle, 8> pool;
    int *p1 = nullptr;
    BotHandle h1 = pool.Allocate(&p1);
    CHECK(h1.Valid() && p1 != nullptr);
    *p1 = 42;
    CHECK(pool.IsAlive(h1) && *pool.Get(h1) == 42);
    CHECK(pool.Free(h1));
    CHECK(!pool.IsAlive(h1));
    CHECK(pool.Get(h1) == nullptr);

    /* Stale handle must fail after slot reuse */
    BotHandle h2 = pool.Allocate();
    CHECK(h2.Valid() && h2.Index() == h1.Index());
    CHECK(h2 != h1);
    CHECK(!pool.IsAlive(h1));
    CHECK(pool.IsAlive(h2));

    /* O(1) EdictRegistry edge cases (including removing down to 0, out-of-range) */
    EdictRegistry reg;
    CHECK(!reg.Register(-1));
    CHECK(!reg.Register(BOT_MAX_EDICTS));
    CHECK(reg.Register(5, BOT_ENTCAT_ITEM));
    CHECK(reg.Register(12, BOT_ENTCAT_DOOR));
    CHECK(reg.Register(5, BOT_ENTCAT_ITEM | BOT_ENTCAT_WEAPON)); /* idempotent update */
    CHECK(reg.Count() == 2);
    CHECK(reg.Categories(5) == (BOT_ENTCAT_ITEM | BOT_ENTCAT_WEAPON));

    CHECK(reg.Unregister(5));
    CHECK(!reg.Contains(5));
    CHECK(reg.Contains(12));
    CHECK(reg.Count() == 1);

    /* Remove last element -> zero count, no underflow */
    CHECK(reg.Unregister(12));
    CHECK(reg.Count() == 0);
    CHECK(!reg.Unregister(12));
}

static void TestProfilerHistogram() {
    BotProfiler prof;
    /* Record 100 frames: 50 at 200us (bucket 0: <=0.25ms), 45 at 600us (bucket 2: <=0.75ms),
     * 4 at 1800us (bucket 7: <=2.00ms), 1 at 70000us (overflow bucket 256) */
    for (int i = 0; i < 50; ++i) prof.RecordFrameUs(200);
    for (int i = 0; i < 45; ++i) prof.RecordFrameUs(600);
    for (int i = 0; i < 4; ++i) prof.RecordFrameUs(1800);
    prof.RecordFrameUs(70000);

    bot_profile_stats_t st{};
    prof.Export(st, 8, 120);
    CHECK(st.sample_count == 100);
    CHECK(st.min_us == 200);
    CHECK(st.max_us == 70000);
    CHECK(st.histogram[0] == 50);
    CHECK(st.histogram[2] == 45);
    CHECK(st.histogram[7] == 4);
    CHECK(st.histogram[256] == 1);
    CHECK_NEAR(st.p50_ms, 0.25f, 1e-4f);
    CHECK_NEAR(st.p95_ms, 0.75f, 1e-4f);
    CHECK_NEAR(st.p99_ms, 2.00f, 1e-4f);
    CHECK_NEAR(st.max_ms, 70.0f, 1e-4f);
    CHECK(st.active_bots == 8);
    CHECK(st.registered_edicts == 120);
}

struct MockClock {
    uint64_t now = 1000;
};

static uint64_t MockMicros(void *ud) {
    auto *mc = static_cast<MockClock *>(ud);
    uint64_t v = mc->now;
    mc->now += 350; /* simulate 0.35ms think tick */
    return v;
}

static void TestCoreFacadeAndMalformedInputs() {
    CHECK(BotCore_Create(nullptr) == nullptr);

    MockClock clock{};
    bot_world_bridge_t bridge{};
    bridge.user_data = &clock;
    bridge.microseconds = MockMicros;

    bot_core_t *core = BotCore_Create(&bridge);
    CHECK(core != nullptr);

    /* Unloaded map / null request guards */
    bot_path_info_t info{};
    CHECK(!BotCore_GetPathToGoal(core, nullptr, &info));
    CHECK(info.return_code == BOT_PATH_NO_NAV_AVAILABLE);

    /* Missing walk/swim flag returns exact error code */
    bot_path_request_t req{};
    req.path_flags = 0;
    req.ignore_node_flags = false;
    CHECK(!BotCore_GetPathToGoal(core, &req, &info));
    CHECK(info.return_code == BOT_PATH_MISSING_WALK_OR_SWIM_FLAG);

    /* Register edicts before OnMapLoad (mirrors SpawnEntities ordering) */
    BotCore_OnMapUnload(core);
    BotCore_RegisterEdict(core, 10);
    BotCore_RegisterEdict(core, 20);
    BotCore_OnMapLoad(core, "q2dm1");
    BotCore_PreFrame(core);
    BotCore_PostFrame(core);

    bot_profile_stats_t st{};
    BotCore_GetProfileStats(core, &st);
    CHECK(st.registered_edicts == 2);
    CHECK(st.sample_count == 1);
    CHECK(st.max_us == 350);

    BotCore_UnRegisterEdict(core, 10);
    BotCore_GetProfileStats(core, &st);
    CHECK(st.registered_edicts == 1);

    BotCore_OnMapUnload(core);
    BotCore_GetProfileStats(core, &st);
    CHECK(st.registered_edicts == 0);

    BotCore_Destroy(core);
}

int main() {
    TestMathAndReflection();
    TestHandlesAndEdictRegistry();
    TestProfilerHistogram();
    TestCoreFacadeAndMalformedInputs();
    std::printf("bot_core_tests: ALL PASSED\n");
    return 0;
}
