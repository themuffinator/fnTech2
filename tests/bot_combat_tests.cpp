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
#include "bot_chat.hpp"
#include "bot_combat.hpp"
#include "bot_core.hpp"
#include "bot_manager.hpp"
#include "bot_movement.hpp"
#include "bot_objective.hpp"
#include "bot_tactics.hpp"
#include "bot_traits.hpp"
#include "bot_weapons.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

using namespace fntech2::bot;

/* Global allocation counter for zero-per-frame-allocation verification */
static std::atomic<uint64_t> g_allocCount{0};
static std::atomic<bool> g_trackAllocs{false};

void *operator new(std::size_t sz) {
    if (g_trackAllocs.load(std::memory_order_relaxed)) {
        g_allocCount.fetch_add(1, std::memory_order_relaxed);
    }
    void *p = std::malloc(sz ? sz : 1);
    if (!p) std::abort();
    return p;
}
void operator delete(void *p) noexcept {
    std::free(p);
}
void operator delete(void *p, std::size_t) noexcept {
    std::free(p);
}

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL: %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                            \
        }                                                                        \
    } while (0)

namespace {

struct BoxSolid {
    Vec3 mins;
    Vec3 maxs;
    uint32_t contents = BOT_CONTENTS_SOLID;
};

struct SyntheticCombatWorld {
    std::vector<BoxSolid> solids;
    std::vector<bot_entity_snapshot_t> ents;
    std::vector<bot_bsp_brush_t> brushes;
    std::vector<bot_bsp_brushside_t> sides;
    std::vector<bot_bsp_submodel_t> submodels;
    int32_t chatSentCount = 0;
    int32_t usercmdCount = 0;
    int32_t nextClientSlot = 0;
    uint32_t serverTimeMs = 1000;

    void AddBox(const Vec3 &mn, const Vec3 &mx, uint32_t contents = BOT_CONTENTS_SOLID) {
        solids.push_back({mn, mx, contents});
        bot_bsp_brush_t b{};
        b.contents = contents;
        b.first_side = static_cast<uint32_t>(sides.size());
        b.num_sides = 6;
        b.model_index = 0;
        const bot_bsp_brushside_t s[6] = {
            {{ 1, 0, 0},  mx.x, 0},
            {{-1, 0, 0}, -mn.x, 0},
            {{ 0, 1, 0},  mx.y, 0},
            {{ 0,-1, 0}, -mn.y, 0},
            {{ 0, 0, 1},  mx.z, 0},
            {{ 0, 0,-1}, -mn.z, 0},
        };
        for (const auto &side : s) sides.push_back(side);
        brushes.push_back(b);
    }

    bot_trace_t Trace(const Vec3 &start, const Vec3 &mins, const Vec3 &maxs,
                      const Vec3 &end, uint32_t mask) const {
        bot_trace_t out{};
        out.fraction = 1.0f;
        end.ToArray(out.endpos);
        out.entnum = -1;

        const Vec3 delta = end - start;
        for (const BoxSolid &b : solids) {
            if ((b.contents & mask) == 0) continue;
            const Vec3 expMin = b.mins - maxs;
            const Vec3 expMax = b.maxs - mins;

            float t0 = 0.0f;
            float t1 = 1.0f;
            Vec3 hitNormal{0.0f, 0.0f, 1.0f};
            bool inside = true;
            bool missed = false;

            for (int a = 0; a < 3; ++a) {
                if (start[a] < expMin[a] || start[a] > expMax[a]) inside = false;
                if (std::fabs(delta[a]) < 1e-6f) {
                    if (start[a] < expMin[a] || start[a] > expMax[a]) {
                        missed = true;
                        break;
                    }
                } else {
                    const float inv = 1.0f / delta[a];
                    float enter = (expMin[a] - start[a]) * inv;
                    float exit = (expMax[a] - start[a]) * inv;
                    Vec3 n{};
                    if (enter <= exit) {
                        n[a] = -1.0f;
                    } else {
                        std::swap(enter, exit);
                        n[a] = 1.0f;
                    }
                    if (enter > t0) {
                        t0 = enter;
                        hitNormal = n;
                    }
                    if (exit < t1) t1 = exit;
                    if (t0 > t1) {
                        missed = true;
                        break;
                    }
                }
            }
            if (missed) continue;
            if (inside) {
                out.startsolid = true;
                out.allsolid = true;
                out.fraction = 0.0f;
                start.ToArray(out.endpos);
                out.contents = b.contents;
                out.entnum = 0;
                return out;
            }
            if (t0 >= 0.0f && t0 < out.fraction) {
                out.fraction = t0;
                const Vec3 hp = start + delta * t0;
                hp.ToArray(out.endpos);
                hitNormal.ToArray(out.plane_normal);
                out.contents = b.contents;
                out.entnum = 0;
            }
        }
        return out;
    }

    uint32_t PointContents(const Vec3 &p) const {
        uint32_t c = 0u;
        for (const BoxSolid &b : solids) {
            if (p.x >= b.mins.x && p.x <= b.maxs.x &&
                p.y >= b.mins.y && p.y <= b.maxs.y &&
                p.z >= b.mins.z && p.z <= b.maxs.z) {
                c |= b.contents;
            }
        }
        return c;
    }

    bot_world_bridge_t MakeBridge() {
        bot_world_bridge_t br{};
        br.user_data = this;
        br.trace = [](void *ud, const float s[3], const float mn[3], const float mx[3],
                      const float e[3], int32_t, uint32_t mask) -> bot_trace_t {
            const Vec3 vmn = mn ? Vec3{mn} : Vec3{};
            const Vec3 vmx = mx ? Vec3{mx} : Vec3{};
            return static_cast<SyntheticCombatWorld *>(ud)->Trace(Vec3{s}, vmn, vmx, Vec3{e}, mask);
        };
        br.point_contents = [](void *ud, const float p[3]) -> uint32_t {
            return static_cast<SyntheticCombatWorld *>(ud)->PointContents(Vec3{p});
        };
        br.get_bsp_world = [](void *ud, bot_bsp_world_view_t *v) -> bool {
            auto *w = static_cast<SyntheticCombatWorld *>(ud);
            if (w->brushes.empty()) return false;
            std::memset(v, 0, sizeof(*v));
            v->map_name = "test_arena";
            v->checksum = 0x12345678u;
            v->entity_string = "";
            v->num_brushes = static_cast<uint32_t>(w->brushes.size());
            v->brushes = w->brushes.data();
            v->num_sides = static_cast<uint32_t>(w->sides.size());
            v->sides = w->sides.data();
            w->submodels.resize(1);
            w->submodels[0] = {{-512, -512, -64}, {512, 512, 256}, {0, 0, 0}};
            v->num_submodels = 1;
            v->submodels = w->submodels.data();
            v->world_mins[0] = -512; v->world_mins[1] = -512; v->world_mins[2] = -64;
            v->world_maxs[0] = 512;  v->world_maxs[1] = 512;  v->world_maxs[2] = 256;
            return true;
        };
        br.get_num_edicts = [](void *ud) -> int32_t {
            return static_cast<int32_t>(static_cast<SyntheticCombatWorld *>(ud)->ents.size());
        };
        br.get_max_edicts = [](void *) -> int32_t { return 256; };
        br.read_entity = [](void *ud, int32_t entnum, bot_entity_snapshot_t *out) -> bool {
            auto *w = static_cast<SyntheticCombatWorld *>(ud);
            if (entnum < 0 || static_cast<size_t>(entnum) >= w->ents.size()) return false;
            if (!w->ents[static_cast<size_t>(entnum)].inuse) return false;
            *out = w->ents[static_cast<size_t>(entnum)];
            return true;
        };
        br.get_gamemode = [](void *ud, bot_gamemode_info_t *out) {
            auto *w = static_cast<SyntheticCombatWorld *>(ud);
            std::memset(out, 0, sizeof(*out));
            out->is_rerelease = true;
            out->deathmatch = true;
            out->maxclients = 16;
            out->frame_time_ms = 25;
            out->server_time_ms = w->serverTimeMs;
            out->gravity = 800.0f;
        };
        br.get_item_id = [](void *, const char *cls) -> int32_t {
            if (!cls) return 0;
            if (std::strcmp(cls, "weapon_blaster") == 0) return 1;
            if (std::strcmp(cls, "weapon_shotgun") == 0) return 2;
            if (std::strcmp(cls, "weapon_supershotgun") == 0) return 3;
            if (std::strcmp(cls, "weapon_machinegun") == 0) return 4;
            if (std::strcmp(cls, "weapon_chaingun") == 0) return 5;
            if (std::strcmp(cls, "weapon_rocketlauncher") == 0) return 8;
            if (std::strcmp(cls, "weapon_railgun") == 0) return 10;
            if (std::strcmp(cls, "weapon_plasmabeam") == 0) return 17;
            if (std::strcmp(cls, "ammo_shells") == 0) return 30;
            if (std::strcmp(cls, "ammo_bullets") == 0) return 31;
            if (std::strcmp(cls, "ammo_rockets") == 0) return 32;
            if (std::strcmp(cls, "ammo_slugs") == 0) return 33;
            if (std::strcmp(cls, "ammo_cells") == 0) return 34;
            return 0;
        };
        br.alloc_bot_slot = [](void *ud, const char *name, const char *, const char *, int32_t) -> int32_t {
            auto *w = static_cast<SyntheticCombatWorld *>(ud);
            const int32_t slot = w->nextClientSlot++;
            const int32_t entnum = slot + 1;
            if (static_cast<size_t>(entnum) >= w->ents.size()) {
                w->ents.resize(static_cast<size_t>(entnum) + 1);
            }
            bot_entity_snapshot_t &e = w->ents[static_cast<size_t>(entnum)];
            std::memset(&e, 0, sizeof(e));
            e.inuse = true;
            e.entnum = entnum;
            e.client_num = slot;
            e.categories = BOT_ENTCAT_PLAYER | BOT_ENTCAT_BOT;
            e.health = 100;
            e.max_health = 100;
            e.on_ground = true;
            e.origin[0] = -120.0f + static_cast<float>(slot) * 48.0f;
            e.origin[1] = 0.0f;
            e.origin[2] = 24.0f;
            e.mins[0] = -16; e.mins[1] = -16; e.mins[2] = -24;
            e.maxs[0] = 16;  e.maxs[1] = 16;  e.maxs[2] = 32;
            e.netname = name;
            return slot;
        };
        br.free_bot_slot = [](void *ud, int32_t cnum, const char *) {
            auto *w = static_cast<SyntheticCombatWorld *>(ud);
            const size_t idx = static_cast<size_t>(cnum + 1);
            if (idx < w->ents.size()) w->ents[idx].inuse = false;
        };
        br.emit_usercmd = [](void *ud, int32_t, const bot_usercmd_t *) {
            ++static_cast<SyntheticCombatWorld *>(ud)->usercmdCount;
        };
        br.send_chat = [](void *ud, int32_t, bool, const char *) {
            ++static_cast<SyntheticCombatWorld *>(ud)->chatSentCount;
        };
        return br;
    }
};

bot_entity_snapshot_t MakePlayerSnap(int32_t entnum, int32_t team, const Vec3 &org, int32_t hp = 100) {
    bot_entity_snapshot_t s{};
    s.inuse = true;
    s.entnum = entnum;
    s.client_num = entnum - 1;
    s.team = team;
    s.categories = BOT_ENTCAT_PLAYER;
    s.health = hp;
    s.max_health = 100;
    s.on_ground = true;
    s.takes_damage = true;
    org.ToArray(s.origin);
    s.mins[0] = -16; s.mins[1] = -16; s.mins[2] = -24;
    s.maxs[0] = 16;  s.maxs[1] = 16;  s.maxs[2] = 32;
    return s;
}

int TestTraitsAndStyles() {
    TraitDatabase db;
    WeaponCatalog wc;
    CHECK(db.Styles().size() >= 6);
    CHECK(db.Characters().size() >= 16);

    /* Continuous fractional skill curve monotonicity */
    const BotTraits s1 = EvaluateSkillCurve(1.0f);
    const BotTraits s25 = EvaluateSkillCurve(2.5f);
    const BotTraits s5 = EvaluateSkillCurve(5.0f);
    CHECK(s1.aimNoiseDeg > s25.aimNoiseDeg && s25.aimNoiseDeg > s5.aimNoiseDeg);
    CHECK(s1.turnSpeedDeg < s25.turnSpeedDeg && s25.turnSpeedDeg < s5.turnSpeedDeg);
    CHECK(s1.aimTrackTimeConst > s5.aimTrackTimeConst);

    /* Reflected variance never produces boundary clamping pileup or out-of-range values */
    FastRng rng(42);
    for (int i = 0; i < 100; ++i) {
        const BotTraits r = db.ResolveTraits(5.0f, 0.8f, nullptr, "sniper", rng);
        CHECK(r.effectiveSkill >= 1.0f && r.effectiveSkill <= 5.0f);
        CHECK(r.combatPreferredRange >= 600.0f); /* sniper style override */
    }

    /* Custom .style + .bot text parsing + hard clamp enforcement */
    CHECK(db.ParseStyleText("style teststyle {\n set aggression 99.0\n scale turnSpeedDeg 0.01\n}\n"));
    CHECK(db.ParseCharacterText(
        "bot TestHero {\n skin male/grunt\n style teststyle\n weapon_bias weapon_railgun 1.8\n add aimNoiseDeg -50\n}\n",
        wc));
    const BotCharacterDef *hero = db.FindCharacter("TestHero");
    CHECK(hero != nullptr);
    const BotTraits ht = db.ResolveTraits(3.0f, 0.0f, hero, nullptr, rng);
    CHECK(ht.aggression <= 0.98f + 1e-4f);
    CHECK(ht.turnSpeedDeg >= 160.0f - 1e-4f);
    CHECK(ht.aimNoiseDeg >= 0.15f - 1e-4f);
    CHECK(std::fabs(ht.weaponBias[static_cast<size_t>(WeaponKind::Railgun)] - 1.8f) < 1e-3f);
    return 0;
}

int TestShotSafetyRules() {
    SyntheticCombatWorld w;
    w.AddBox({-512, -512, -32}, {512, 512, 0}); /* Floor */
    bot_world_bridge_t br = w.MakeBridge();

    WeaponCatalog wc;
    wc.Bind(br, true);

    bot_gamemode_info_t mode{};
    mode.is_rerelease = true;
    mode.teamplay = true;
    mode.gravity = 800.0f;

    /* Case 1: Piercing Railgun rejects shot when teammate stands BEHIND target */
    EntityFrameCache cache;
    cache.Init();
    bot_entity_snapshot_t shooter = MakePlayerSnap(1, 1, {0, 0, 24});
    bot_entity_snapshot_t enemy = MakePlayerSnap(2, 2, {200, 0, 24});
    bot_entity_snapshot_t mateBehind = MakePlayerSnap(3, 1, {360, 0, 24});
    cache.all = {shooter, enemy, mateBehind};
    cache.players = {0, 1, 2};

    const auto railRes = BotCombat::EvaluateShotSafety(
        br, shooter, wc.Spec(WeaponKind::Railgun),
        {0, 0, 46}, {1, 0, 0}, enemy.entnum, {200, 0, 40}, cache, mode, false);
    CHECK(!railRes.safe);
    CHECK(railRes.reason == BotCombat::ShotRejectReason::RailgunTeammateBehindTarget);

    /* Case 2: Explosive teammate void-knockback check EVEN WITH DF_NO_FRIENDLY_FIRE! */
    SyntheticCombatWorld cliffW;
    cliffW.AddBox({-200, -200, -32}, {260, 50, 0}); /* Floor ends at Y=50; open void beyond Y=50 */
    cliffW.AddBox({210, -16, 0}, {225, 16, 96});    /* Impact wall at X=210 (impact ~ X=206, Y=0) */
    bot_world_bridge_t cliffBr = cliffW.MakeBridge();
    mode.dmflags = BOT_DMFLAG_NO_FRIENDLY_FIRE;
    bot_entity_snapshot_t mateOnEdge = MakePlayerSnap(3, 1, {200, 38, 24}); /* Unshielded on Y=50 cliff edge */
    bot_entity_snapshot_t enemyNearEdge = MakePlayerSnap(2, 2, {202, 0, 24});
    cache.all = {shooter, enemyNearEdge, mateOnEdge};
    cache.players = {0, 1, 2};
    const auto voidRes = BotCombat::EvaluateShotSafety(
        cliffBr, shooter, wc.Spec(WeaponKind::RocketLauncher),
        {0, 0, 46}, {1, 0, 0}, enemyNearEdge.entnum, {202, 0, 40}, cache, mode, false);
    CHECK(!voidRes.safe);
    CHECK(voidRes.reason == BotCombat::ShotRejectReason::TeammateVoidKnockback);

    /* Case 3: Self-splash honors Quad scaling AND cover blocking */
    SyntheticCombatWorld splashW;
    splashW.AddBox({-200, -200, -32}, {200, 200, 0});
    splashW.AddBox({50, -64, 0}, {66, 64, 96}); /* Wall 50u ahead */
    bot_world_bridge_t splashBr = splashW.MakeBridge();
    EntityFrameCache emptyCache;
    emptyCache.Init();
    bot_entity_snapshot_t quadShooter = MakePlayerSnap(1, 1, {0, 0, 24}, 100);
    quadShooter.has_quad = true;
    const auto quadSelf = BotCombat::EvaluateShotSafety(
        splashBr, quadShooter, wc.Spec(WeaponKind::RocketLauncher),
        {0, 0, 46}, {1, 0, 0}, 2, {55, 0, 46}, emptyCache, mode, true);
    CHECK(!quadSelf.safe);
    CHECK(quadSelf.reason == BotCombat::ShotRejectReason::SelfSplashLethal);

    /* Case 4: Underwater electric discharge guard rejects PlasmaBeam */
    bot_entity_snapshot_t submerged = MakePlayerSnap(1, 1, {0, 0, 24}, 100);
    submerged.in_water = true;
    submerged.waterlevel = 3;
    const auto uwRes = BotCombat::EvaluateShotSafety(
        br, submerged, wc.Spec(WeaponKind::PlasmaBeam),
        {0, 0, 46}, {1, 0, 0}, 2, {200, 0, 46}, emptyCache, mode, false);
    CHECK(!uwRes.safe);
    CHECK(uwRes.reason == BotCombat::ShotRejectReason::UnderwaterDischarge);

    return 0;
}

int TestWeaponScoringAndDodge() {
    SyntheticCombatWorld w;
    w.AddBox({-512, -512, -32}, {512, 512, 0});
    bot_world_bridge_t br = w.MakeBridge();

    WeaponCatalog wc;
    wc.Bind(br, true);

    bot_gamemode_info_t mode{};
    mode.is_rerelease = true;

    int32_t inv[BOT_MAX_ITEMS]{};
    inv[1] = 1; inv[3] = 1; inv[8] = 1; inv[10] = 1; inv[17] = 1;
    inv[30] = 40; inv[32] = 25; inv[33] = 20; inv[34] = 100;

    bot_entity_snapshot_t bot = MakePlayerSnap(1, 1, {0, 0, 24}, 100);
    bot.inventory = inv;
    BotTraits traits = EvaluateSkillCurve(4.0f);

    /* Long range + airborne low-HP target -> Railgun beats Rocket Launcher */
    const auto longPick = BotCombat::SelectBestWeapon(
        bot, WeaponKind::Blaster, 900.0f, 25.0f, true, 1, traits, wc, mode);
    CHECK(longPick.weapon == WeaponKind::Railgun);

    /* Mid-range 3-enemy cluster -> Rocket Launcher excels */
    const auto clusterPick = BotCombat::SelectBestWeapon(
        bot, WeaponKind::Blaster, 360.0f, 100.0f, false, 3, traits, wc, mode);
    CHECK(clusterPick.weapon == WeaponKind::RocketLauncher);

    /* Underwater -> never picks PlasmaBeam */
    bot.in_water = true;
    bot.waterlevel = 3;
    traits.weaponBias[static_cast<size_t>(WeaponKind::PlasmaBeam)] = 2.5f;
    const auto uwPick = BotCombat::SelectBestWeapon(
        bot, WeaponKind::Blaster, 220.0f, 100.0f, false, 1, traits, wc, mode);
    CHECK(uwPick.weapon != WeaponKind::PlasmaBeam);

    /* Incoming rocket triggers perpendicular dodge; wall-blocked rocket ignored */
    EntityFrameCache projCache;
    projCache.Init();
    bot_entity_snapshot_t rocket{};
    rocket.inuse = true;
    rocket.entnum = 20;
    rocket.owner_num = 2;
    rocket.categories = BOT_ENTCAT_PROJECTILE | BOT_ENTCAT_EXPLOSIVE;
    rocket.origin[0] = 200.0f; rocket.origin[1] = 0.0f; rocket.origin[2] = 36.0f;
    rocket.velocity[0] = -650.0f; rocket.velocity[1] = 0.0f; rocket.velocity[2] = 0.0f;
    projCache.all.push_back(rocket);
    projCache.projectiles.push_back(0);

    bot.in_water = false;
    bot.waterlevel = 0;
    const auto threat = BotCombat::ScanProjectileThreats(br, bot, projCache);
    CHECK(threat.active);
    CHECK(std::fabs(threat.dodgeDir.y) > 0.5f);

    /* Self-owned freshly fired rocket flying away must NOT trigger self-dodge,
     * while a bounced own explosive flying back toward the bot MUST still be dodged. */
    projCache.all[0].owner_num = bot.entnum;
    const auto bouncedSelfThreat = BotCombat::ScanProjectileThreats(br, bot, projCache);
    CHECK(bouncedSelfThreat.active);
    projCache.all[0].origin[0] = 24.0f;
    projCache.all[0].velocity[0] = 650.0f; /* flying away */
    const auto ownOutgoingThreat = BotCombat::ScanProjectileThreats(br, bot, projCache);
    CHECK(!ownOutgoingThreat.active);

    return 0;
}

int TestFallGuardAndObjectiveAllocation() {
    /* Fall-damage & lava/void guard */
    SyntheticCombatWorld w;
    w.AddBox({-128, -128, -32}, {128, 128, 0}); /* Platform ends at X=+128; void beyond */
    w.AddBox({-256, -128, -64}, {-128, 128, -16}, BOT_CONTENTS_LAVA); /* Lava to the left */
    bot_world_bridge_t br = w.MakeBridge();

    bot_entity_snapshot_t nearRight = MakePlayerSnap(1, 1, {118, 0, 24}, 100);
    CHECK(!IsStepSafeFromFallAndHazard(br, nearRight, {1, 0, 0}, 800.0f, false, false));
    CHECK(IsStepSafeFromFallAndHazard(br, nearRight, {-1, 0, 0}, 800.0f, false, false));

    bot_entity_snapshot_t nearLava = MakePlayerSnap(1, 1, {-116, 0, 24}, 100);
    CHECK(!IsStepSafeFromFallAndHazard(br, nearLava, {-1, 0, 0}, 800.0f, false, false));

    /* Stateless deterministic CTF BotObjective role allocation */
    bot_gamemode_info_t ctfMode{};
    ctfMode.ctf = true;
    ctfMode.teamplay = true;

    BotObjective::FlagInfo red{};
    red.present = true; red.atBase = true; red.homePos = {0, 0, 0}; red.pos = {0, 0, 0}; red.entnum = 50;
    BotObjective::FlagInfo blue{};
    blue.present = true; blue.atBase = true; blue.homePos = {1000, 0, 0}; blue.pos = {1000, 0, 0}; blue.entnum = 51;

    /* 5 bots on Red team: 1 defender + 2 attackers, leaving 2 surplus bots FREE! */
    BotObjective::TeamBotDesc descs[5]{};
    for (int i = 0; i < 5; ++i) {
        descs[i].botSlot = i;
        descs[i].entnum = i + 1;
        descs[i].team = 1;
        descs[i].origin = {static_cast<float>(i * 150), 0.0f, 0.0f};
        descs[i].alive = true;
        descs[i].objectiveFocus = 0.8f;
    }
    EntityFrameCache emptyCache;
    emptyCache.Init();
    BotObjective::TeamRoleAssignment a1[5]{}, a2[5]{};
    BotObjective::AssignTeamRoles(descs, 5, emptyCache, ctfMode, red, blue, a1);
    BotObjective::AssignTeamRoles(descs, 5, emptyCache, ctfMode, red, blue, a2);

    int defenders = 0, attackers = 0, freeBots = 0;
    for (int i = 0; i < 5; ++i) {
        CHECK(a1[i].role == a2[i].role); /* Strictly deterministic */
        if (a1[i].role == BotTeamRole::DefendFlag) ++defenders;
        else if (a1[i].role == BotTeamRole::AttackFlag) ++attackers;
        else if (a1[i].role == BotTeamRole::Free) ++freeBots;
    }
    CHECK(defenders == 1);
    CHECK(attackers == 2);
    CHECK(freeBots == 2); /* Surplus bots stay free to roam / control powerups */

    return 0;
}

int TestAimChatAndZeroPerFrameAllocs() {
    /* ChatEngine typing delay, flood throttle & bounded keyword reply */
    SyntheticCombatWorld w;
    w.AddBox({-400, -400, -32}, {400, 400, 0});
    w.AddBox({-400, -400, 160}, {400, 400, 192});
    w.AddBox({-400, -400, 0}, {-368, 400, 160});
    w.AddBox({ 368, -400, 0}, { 400, 400, 160});
    w.AddBox({-400, -400, 0}, { 400, -368, 160});
    w.AddBox({-400,  368, 0}, { 400,  400, 160});
    bot_world_bridge_t br = w.MakeBridge();

    ChatEngine chat;
    BotAgent b1{}, b2{};
    b1.active = true; b1.clientNum = 0; b1.traits.chatRate = 1.0f; b1.traits.chatDelayScale = 1.0f;
    b2.active = true; b2.clientNum = 1; b2.traits.chatRate = 1.0f; b2.traits.chatDelayScale = 1.0f;
    BotAgent pair[2] = {b1, b2};
    chat.OnHumanChatHeard(pair, 2, 5, false, "gg everyone!", 10.0f, 1.0f, true);
    CHECK(chat.PendingCount() == 1); /* Bounded: at most 1 bot replies */
    chat.Tick(br, 10.1f, true);
    CHECK(w.chatSentCount == 0); /* Still typing! */
    chat.Tick(br, 14.0f, true);
    CHECK(w.chatSentCount == 1); /* Delivered after typing delay */

    /* Full BotCore integration: AddBot, MoveToPoint, PreFrame & ZERO per-frame heap allocs */
    BotCore core(br);
    bot_config_t cfg{};
    cfg.enable = true;
    cfg.nav_lazy = false;
    cfg.skill = 3.0f;
    cfg.skill_variance = 0.25f;
    cfg.chat_enable = false;
    cfg.think_budget_us = 4000;
    cfg.los_budget_per_frame = 24;
    cfg.search_budget_per_frame = 4;
    core.UpdateConfig(cfg);
    core.OnMapLoad("test_arena");

    const int32_t slot0 = core.AddBot("Vanguard", 3.5f, -1, "rusher");
    const int32_t slot1 = core.AddBot("Kestrel", 4.0f, -1, "sniper");
    CHECK(slot0 >= 0 && slot1 >= 0);

    /* Warmup ticks so entity cache & path buffers reach steady-state capacity */
    for (int f = 0; f < 10; ++f) {
        w.serverTimeMs += 25;
        core.PreFrame();
    }
    CHECK(w.usercmdCount >= 20);

    /* Scripted MoveToPoint lifecycle: Started -> InProgress -> Finished */
    const bot_goal_return_t r1 = core.MoveToPoint(slot0 + 1, {120.0f, 0.0f, 24.0f}, 32.0f);
    CHECK(r1 == BOT_GOAL_STARTED);
    const bot_goal_return_t r2 = core.MoveToPoint(slot0 + 1, {120.0f, 0.0f, 24.0f}, 32.0f);
    CHECK(r2 == BOT_GOAL_IN_PROGRESS);
    const bot_goal_return_t r3 = core.MoveToPoint(slot0 + 1, {-120.0f, 0.0f, 24.0f}, 32.0f);
    CHECK(r3 == BOT_GOAL_FINISHED);

    /* Zero per-frame heap allocation audit across 20 steady-state PreFrame ticks */
    g_allocCount.store(0, std::memory_order_relaxed);
    g_trackAllocs.store(true, std::memory_order_relaxed);
    for (int f = 0; f < 20; ++f) {
        w.serverTimeMs += 25;
        core.PreFrame();
    }
    g_trackAllocs.store(false, std::memory_order_relaxed);
    const uint64_t steadyAllocs = g_allocCount.load(std::memory_order_relaxed);
    if (steadyAllocs != 0) {
        std::fprintf(stderr, "FAIL: steady-state PreFrame allocated %llu times (expected 0)\n",
                     static_cast<unsigned long long>(steadyAllocs));
        return 1;
    }

    CHECK(core.KickAllBots() == 2);
    return 0;
}

int TestCtfFlagsAndExtendedModes() {
    SyntheticCombatWorld w;
    w.AddBox({-512, -512, -32}, {512, 512, 0});
    bot_world_bridge_t br = w.MakeBridge();

    /* 1. CTF InspectCtfFlags recognizes BOTH item_flag_team1/2 AND item_flag_team_red/blue + EF_FLAG1/2 (bits 18/19) */
    EntityFrameCache cache;
    cache.Init();

    bot_entity_snapshot_t redFlagEnt{};
    redFlagEnt.inuse = true;
    redFlagEnt.entnum = 40;
    redFlagEnt.solid = 1;
    redFlagEnt.modelindex = 5;
    redFlagEnt.classname = "item_flag_team_red";
    redFlagEnt.categories = BOT_ENTCAT_ITEM | BOT_ENTCAT_OBJECTIVE;
    redFlagEnt.origin[0] = -400.0f; redFlagEnt.origin[1] = 0.0f; redFlagEnt.origin[2] = 24.0f;

    bot_entity_snapshot_t blueFlagEnt{};
    blueFlagEnt.inuse = true;
    blueFlagEnt.entnum = 41;
    blueFlagEnt.solid = 1;
    blueFlagEnt.modelindex = 6;
    blueFlagEnt.classname = "item_flag_team_blue";
    blueFlagEnt.categories = BOT_ENTCAT_ITEM | BOT_ENTCAT_OBJECTIVE;
    blueFlagEnt.origin[0] = 400.0f; blueFlagEnt.origin[1] = 0.0f; blueFlagEnt.origin[2] = 24.0f;

    bot_entity_snapshot_t redCarrier = MakePlayerSnap(1, 1, {0, 0, 24});
    redCarrier.effects = (1ULL << 19); /* EF_FLAG2 (blue flag carried by red player) */
    bot_entity_snapshot_t blueDefender = MakePlayerSnap(2, 2, {250, 0, 24});

    cache.all = {redFlagEnt, blueFlagEnt, redCarrier, blueDefender};
    cache.objectives = {0, 1};
    cache.players = {2, 3};

    BotObjective::FlagInfo rf{}, bf{};
    BotObjective::InspectCtfFlags(cache, rf, bf);
    CHECK(rf.present && rf.atBase);
    CHECK(bf.present && bf.carried && bf.carrierEnt == redCarrier.entnum);

    bot_gamemode_info_t ctfMode{};
    ctfMode.ctf = true;
    ctfMode.teamplay = true;

    BotObjective::TeamBotDesc descs[2]{};
    descs[0] = {0, 1, 1, {0, 0, 24}, true, true, false, 0.8f};
    descs[1] = {1, 2, 2, {250, 0, 24}, true, false, false, 0.8f};
    BotObjective::TeamRoleAssignment assigns[2]{};
    BotObjective::AssignTeamRoles(descs, 2, cache, ctfMode, rf, bf, assigns);
    CHECK(assigns[0].role == BotTeamRole::CaptureFlag);
    CHECK(assigns[1].role == BotTeamRole::InterceptCarrier);

    /* 2. Freeze Tag: frozen enemy not hostile, frozen teammate triggers RescueFrozen + BOT_BUTTON_USE */
    bot_gamemode_info_t ftMode{};
    ftMode.freeze_tag = true;
    ftMode.teamplay = true;
    ftMode.gravity = 800.0f;

    bot_entity_snapshot_t rescuer = MakePlayerSnap(1, 1, {0, 0, 24});
    bot_entity_snapshot_t frozenMate = MakePlayerSnap(2, 1, {40, 0, 24});
    frozenMate.is_frozen = true;
    frozenMate.pm_type = BOT_PM_FREEZE;
    bot_entity_snapshot_t frozenEnemy = MakePlayerSnap(3, 2, {120, 0, 24});
    frozenEnemy.is_frozen = true;
    frozenEnemy.pm_type = BOT_PM_FREEZE;
    bot_entity_snapshot_t activeEnemy = MakePlayerSnap(4, 2, {220, 0, 24});

    CHECK(!IsHostile(rescuer, frozenEnemy, ftMode));
    CHECK(IsHostile(rescuer, activeEnemy, ftMode));
    CHECK(IsTeammate(rescuer, frozenMate, ftMode));

    EntityFrameCache ftCache;
    ftCache.Init();
    ftCache.all = {rescuer, frozenMate, frozenEnemy, activeEnemy};
    ftCache.players = {0, 1, 2, 3};

    BotObjective::TeamBotDesc ftDescs[2]{};
    ftDescs[0] = {0, 1, 1, {0, 0, 24}, true, false, false, 0.8f};
    ftDescs[1] = {1, 2, 1, {40, 0, 24}, false, false, true, 0.8f};
    BotObjective::TeamRoleAssignment ftAssigns[2]{};
    BotObjective::AssignTeamRoles(ftDescs, 2, ftCache, ftMode, rf, bf, ftAssigns);
    CHECK(ftAssigns[0].role == BotTeamRole::RescueFrozen);
    CHECK(ftAssigns[0].targetEnt == frozenMate.entnum);

    BotAgent rescueBot{};
    rescueBot.active = true;
    rescueBot.clientNum = 0;
    rescueBot.entnum = 1;
    rescueBot.self = rescuer;
    rescueBot.goalType = BotGoalType::TeamObjective;
    rescueBot.teamRole = BotTeamRole::RescueFrozen;
    rescueBot.goalPos = Vec3{frozenMate.origin};
    rescueBot.traits = EvaluateSkillCurve(3.0f);
    NavGraph emptyGraph;
    PortalReservationTable resTable;
    const MovementOutput rescueOut = UpdateBotMovement(
        rescueBot, emptyGraph, br, ftCache, ftMode, resTable, {}, false, 0.025f, 10.0f);
    CHECK((rescueOut.buttons & BOT_BUTTON_USE) != 0);

    /* 3. Horde & Co-op: players are teammates (never hostile), monsters ARE hostile */
    bot_gamemode_info_t hordeMode{};
    hordeMode.horde = true;
    hordeMode.deathmatch = true;
    bot_entity_snapshot_t human = MakePlayerSnap(1, 0, {600, 0, 24});
    human.is_bot = false;
    bot_entity_snapshot_t botMate = MakePlayerSnap(2, 0, {0, 0, 24});
    botMate.is_bot = true;
    bot_entity_snapshot_t monster{};
    monster.inuse = true;
    monster.entnum = 30;
    monster.categories = BOT_ENTCAT_MONSTER;
    monster.takes_damage = true;
    monster.health = 100;
    monster.max_health = 100;

    CHECK(!IsHostile(botMate, human, hordeMode));
    CHECK(IsTeammate(botMate, human, hordeMode));
    CHECK(IsHostile(botMate, monster, hordeMode));

    EntityFrameCache hordeCache;
    hordeCache.Init();
    hordeCache.all = {human, botMate, monster};
    hordeCache.players = {0, 1};
    hordeCache.monsters = {2};
    BotObjective::TeamBotDesc hDesc{0, 2, 0, {0, 0, 24}, true, false, false, 0.8f};
    BotObjective::TeamRoleAssignment hAssign{};
    BotObjective::AssignTeamRoles(&hDesc, 1, hordeCache, hordeMode, rf, bf, &hAssign);
    CHECK(hAssign.role == BotTeamRole::HordeDefend);

    bot_gamemode_info_t coopMode{};
    coopMode.coop = true;
    CHECK(!IsHostile(botMate, human, coopMode));
    CHECK(IsHostile(botMate, monster, coopMode));
    BotObjective::AssignTeamRoles(&hDesc, 1, hordeCache, coopMode, rf, bf, &hAssign);
    CHECK(hAssign.role == BotTeamRole::CoopEscort);

    /* 4. Hazard EmergencyEscape applies jump to climb out of lava/water */
    BotAgent hazBot{};
    hazBot.active = true;
    hazBot.self = MakePlayerSnap(1, 0, {0, 0, 24});
    hazBot.self.in_water = true;
    hazBot.self.waterlevel = 3;
    hazBot.goalType = BotGoalType::EmergencyEscape;
    hazBot.goalPos = {0, 0, 150};
    hazBot.traits = EvaluateSkillCurve(3.0f);
    const MovementOutput escOut = UpdateBotMovement(
        hazBot, emptyGraph, br, ftCache, coopMode, resTable, {}, false, 0.025f, 10.0f);
    CHECK((escOut.buttons & BOT_BUTTON_JUMP) != 0);

    return 0;
}

int TestClassicWeaponMemoryAndZeroInterference() {
    SyntheticCombatWorld w;
    w.AddBox({-400, -400, -32}, {400, 400, 0});
    w.AddBox({-400, -400, 160}, {400, 400, 192});
    w.AddBox({-400, -400, 0}, {-368, 400, 160});
    w.AddBox({ 368, -400, 0}, { 400, 400, 160});
    w.AddBox({-400, -400, 0}, { 400, -368, 160});
    w.AddBox({-400,  368, 0}, { 400,  400, 160});
    bot_world_bridge_t br = w.MakeBridge();

    /* 1. Classic Q2 weapon selection uses classic_weapon_mask (no inventory array!) */
    WeaponCatalog wc;
    wc.Bind(br, false);
    bot_gamemode_info_t classicMode{};
    classicMode.is_rerelease = false;
    classicMode.deathmatch = true;

    bot_entity_snapshot_t cbot = MakePlayerSnap(1, 0, {0, 0, 24});
    cbot.inventory = nullptr;
    cbot.weapon = static_cast<int32_t>(WeaponKind::Shotgun);
    cbot.ammo_current = 12;
    cbot.classic_weapon_mask = (1u << static_cast<size_t>(WeaponKind::Blaster)) |
                               (1u << static_cast<size_t>(WeaponKind::Shotgun)) |
                               (1u << static_cast<size_t>(WeaponKind::SuperShotgun)) |
                               (1u << static_cast<size_t>(WeaponKind::Railgun));
    BotTraits traits = EvaluateSkillCurve(4.0f);

    const auto longClassic = BotCombat::SelectBestWeapon(
        cbot, WeaponKind::Shotgun, 950.0f, 50.0f, false, 1, traits, wc, classicMode);
    CHECK(longClassic.weapon == WeaponKind::Railgun);

    const auto closeClassic = BotCombat::SelectBestWeapon(
        cbot, WeaponKind::Railgun, 140.0f, 100.0f, false, 1, traits, wc, classicMode);
    CHECK(closeClassic.weapon == WeaponKind::SuperShotgun);

    /* Classic Rogue underwater electric discharge guard rejects PlasmaBeam */
    cbot.classic_weapon_mask |= (1u << static_cast<size_t>(WeaponKind::PlasmaBeam));
    cbot.in_water = true;
    cbot.waterlevel = 3;
    traits.weaponBias[static_cast<size_t>(WeaponKind::PlasmaBeam)] = 3.0f;
    const auto uwClassic = BotCombat::SelectBestWeapon(
        cbot, WeaponKind::Shotgun, 220.0f, 100.0f, false, 1, traits, wc, classicMode);
    CHECK(uwClassic.weapon != WeaponKind::PlasmaBeam);

    /* 2. Zero interference when bot_enable == 0 (even with nav_lazy == 0) */
    BotCore disabledCore(br);
    bot_config_t disabledCfg{};
    disabledCfg.enable = false;
    disabledCfg.nav_lazy = false;
    disabledCfg.min_clients = 8;
    disabledCfg.skill = 3.0f;
    disabledCore.UpdateConfig(disabledCfg);
    disabledCore.OnMapLoad("test_arena");

    CHECK(disabledCore.AddBot("Vanguard", 3.0f, -1, "") < 0);
    w.usercmdCount = 0;
    for (int f = 0; f < 10; ++f) {
        w.serverTimeMs += 25;
        disabledCore.PreFrame();
        disabledCore.PostFrame();
    }
    bot_profile_stats_t st{};
    disabledCore.GetProfileStats(st);
    CHECK(!st.nav.nav_ready);
    CHECK(st.active_bots == 0);
    CHECK(st.sample_count == 0);
    CHECK(w.usercmdCount == 0);

    return 0;
}

int TestRound6PerceptionLosFreshAndFormatStatusBounds() {
    /* 1. UpdateBotPerception must preserve losFresh=true on ticks within minInterval
     *    (!needTrace && losVisible) and clear losFresh=false only when budget-starved. */
    SyntheticCombatWorld w;
    w.AddBox({-512, -512, -32}, {512, 512, 0}); /* Open arena floor */
    bot_world_bridge_t br = w.MakeBridge();

    bot_gamemode_info_t mode{};
    mode.is_rerelease = true;
    mode.deathmatch = true;
    mode.teamplay = true;
    mode.gravity = 800.0f;

    bot_entity_snapshot_t selfSnap = MakePlayerSnap(1, 1, {0, 0, 24});
    bot_entity_snapshot_t enemySnap = MakePlayerSnap(2, 2, {200, 0, 24});
    EntityFrameCache cache;
    cache.Init();
    cache.all = {selfSnap, enemySnap};
    cache.players = {0, 1};
    cache.indexByEntnum[selfSnap.entnum] = 0;
    cache.indexByEntnum[enemySnap.entnum] = 1;

    BotAgent bot{};
    bot.active = true;
    bot.clientNum = 0;
    bot.entnum = 1;
    bot.self = selfSnap;
    bot.prevHealth = 100;
    bot.viewAngles = {0.0f, 0.0f, 0.0f}; /* facing +X directly at enemy */
    bot.traits = EvaluateSkillCurve(3.0f);

    auto visCache = std::make_unique<VisRowCache>();
    visCache->Clear();
    BotSoundRing soundRing;
    soundRing.Clear();
    bot_nav_stats_t stats{};

    /* Tick 1 (t=10.000): fresh trace succeeds -> losVisible=true, losFresh=true */
    int32_t budget = 16;
    UpdateBotPerception(bot, br, cache, mode, *visCache, soundRing, 10.000f, budget, &stats);
    CHECK(bot.enemyCount == 1);
    CHECK(bot.enemies[0].entnum == 2);
    CHECK(bot.enemies[0].losVisible);
    CHECK(bot.enemies[0].losFresh);
    CHECK(bot.currentEnemyEnt == 2);

    /* Tick 2 (t=10.025, within minInterval <= 0.075s): no trace needed ->
     * must preserve losFresh=true even when budget is 0! */
    budget = 0;
    UpdateBotPerception(bot, br, cache, mode, *visCache, soundRing, 10.025f, budget, &stats);
    CHECK(bot.enemyCount == 1);
    CHECK(bot.enemies[0].losVisible);
    CHECK(bot.enemies[0].losFresh);

    /* Tick 3 (t=10.200, past minInterval) with budget=0 (starved):
     * must clear losFresh=false while keeping short awareness losVisible=true. */
    budget = 0;
    UpdateBotPerception(bot, br, cache, mode, *visCache, soundRing, 10.200f, budget, &stats);
    CHECK(bot.enemyCount == 1);
    CHECK(bot.enemies[0].losVisible);
    CHECK(!bot.enemies[0].losFresh);

    /* Tick 4 (t=10.800, > 0.65s since lastSeenTime) with budget=0:
     * awareness expires -> losVisible=false and losFresh=false. */
    budget = 0;
    UpdateBotPerception(bot, br, cache, mode, *visCache, soundRing, 10.800f, budget, &stats);
    CHECK(bot.enemyCount == 1);
    CHECK(!bot.enemies[0].losVisible);
    CHECK(!bot.enemies[0].losFresh);

    /* 2. BotManager::FormatStatus must clamp snprintf return values so tiny buffers
     *    never underflow remaining size or write past bufSize. */
    auto mgr = std::make_unique<BotManager>();
    bot_config_t cfg{};
    cfg.enable = true;
    cfg.skill = 3.0f;
    cfg.min_clients = 0;
    auto nav = std::make_unique<NavSystem>();
    mgr->OnMapLoad(br, cfg);
    CHECK(mgr->AddBot(br, cfg, *nav, stats, "Vanguard", 3.0f, 1, "") >= 0);
    CHECK(mgr->AddBot(br, cfg, *nav, stats, "Ranger", 3.5f, 2, "") >= 0);

    char tinyWithCanary[24];
    std::memset(tinyWithCanary, 0x5A, sizeof(tinyWithCanary));
    const uint32_t tinyLen = mgr->FormatStatus(
        tinyWithCanary, 16, "a_very_long_map_name_exceeding_sixteen_bytes", 123, true);
    CHECK(tinyLen < 16);
    CHECK(tinyWithCanary[15] == '\0');
    for (size_t i = 16; i < sizeof(tinyWithCanary); ++i) {
        CHECK(static_cast<unsigned char>(tinyWithCanary[i]) == 0x5Au);
    }

    char medWithCanary[80];
    std::memset(medWithCanary, 0xA5, sizeof(medWithCanary));
    const uint32_t medLen = mgr->FormatStatus(medWithCanary, 64, "q2dm1", 64, true);
    CHECK(medLen < 64);
    CHECK(medWithCanary[63] == '\0');
    for (size_t i = 64; i < sizeof(medWithCanary); ++i) {
        CHECK(static_cast<unsigned char>(medWithCanary[i]) == 0xA5u);
    }

    char fullBuf[1024];
    const uint32_t fullLen = mgr->FormatStatus(fullBuf, sizeof(fullBuf), "q2dm1", 64, true);
    CHECK(fullLen > medLen && fullLen < sizeof(fullBuf));
    CHECK(std::strstr(fullBuf, "map=q2dm1") != nullptr);

    return 0;
}

} // namespace

int main() {
    if (TestTraitsAndStyles() != 0) return 1;
    if (TestShotSafetyRules() != 0) return 1;
    if (TestWeaponScoringAndDodge() != 0) return 1;
    if (TestFallGuardAndObjectiveAllocation() != 0) return 1;
    if (TestAimChatAndZeroPerFrameAllocs() != 0) return 1;
    if (TestCtfFlagsAndExtendedModes() != 0) return 1;
    if (TestClassicWeaponMemoryAndZeroInterference() != 0) return 1;
    if (TestRound6PerceptionLosFreshAndFormatStatusBounds() != 0) return 1;

    std::printf("bot_combat_tests: ALL PASSED\n");
    return 0;
}
