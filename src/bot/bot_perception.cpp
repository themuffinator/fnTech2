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

#include "bot_perception.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace fntech2::bot {

namespace {

bool ContainsIgnoreCase(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) {
        return false;
    }
    const size_t nlen = std::strlen(needle);
    for (const char *p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i]) {
            char a = p[i];
            char b = needle[i];
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
            if (a != b) break;
            ++i;
        }
        if (i == nlen) {
            return true;
        }
    }
    return false;
}

Vec3 BotEyePos(const bot_entity_snapshot_t &snap) {
    const float vh = (snap.viewheight != 0)
                         ? static_cast<float>(snap.viewheight)
                         : (snap.is_crouching ? kEyeHeightCrouch : kEyeHeightStand);
    return Vec3{snap.origin[0], snap.origin[1], snap.origin[2] + vh};
}

} // namespace

void VisRowCache::Clear() {
    for (auto &t : tags_) {
        t.cluster = -1;
        t.rowBytes = 0;
        t.stamp = 0;
    }
    stampCounter_ = 0;
}

int VisRowCache::FetchRowSlot(const bot_world_bridge_t &bridge,
                              int32_t cluster,
                              bool phs,
                              bot_nav_stats_t *stats) {
    if (cluster < 0 || !bridge.cluster_vis_row) {
        return -1;
    }

    size_t lruSlot = 0;
    uint32_t oldestStamp = 0xFFFFFFFFu;

    for (size_t i = 0; i < kSlots; ++i) {
        Tag &t = tags_[i];
        if (t.cluster == cluster && t.phs == phs && t.rowBytes > 0) {
            t.stamp = ++stampCounter_;
            if (stats) {
                ++stats->pvs_cache_hits;
            }
            return static_cast<int>(i);
        }
        if (t.cluster < 0 || t.stamp < oldestStamp) {
            oldestStamp = t.stamp;
            lruSlot = i;
        }
    }

    if (stats) {
        ++stats->pvs_cache_misses;
    }

    Tag &slot = tags_[lruSlot];
    size_t rowBytes = 0;
    if (!bridge.cluster_vis_row(bridge.user_data, cluster, phs,
                                bits_[lruSlot].data(), bits_[lruSlot].size(), &rowBytes) ||
        rowBytes == 0) {
        slot.cluster = -1;
        slot.rowBytes = 0;
        return -1;
    }
    slot.cluster = cluster;
    slot.phs = phs;
    slot.rowBytes = rowBytes;
    slot.stamp = ++stampCounter_;
    return static_cast<int>(lruSlot);
}

bool VisRowCache::InVisFromCluster(const bot_world_bridge_t &bridge,
                                   int32_t c1,
                                   int32_t area1,
                                   const Vec3 &p1Fallback,
                                   const Vec3 &p2,
                                   bool phs,
                                   bot_nav_stats_t *stats) {
    if (bridge.cluster_for_point && bridge.cluster_vis_row) {
        if (c1 < 0) {
            return true;
        }
        float a2[3];
        p2.ToArray(a2);
        int32_t area2 = 0;
        const int32_t c2 = bridge.cluster_for_point(bridge.user_data, a2, &area2);
        if (c2 < 0) {
            return true;
        }
        if (bridge.areas_connected && !bridge.areas_connected(bridge.user_data, area1, area2)) {
            return false;
        }
        const int slot = FetchRowSlot(bridge, c1, phs, stats);
        if (slot >= 0) {
            const size_t byteIdx = static_cast<size_t>(c2 >> 3);
            if (byteIdx < tags_[static_cast<size_t>(slot)].rowBytes) {
                return (bits_[static_cast<size_t>(slot)][byteIdx] & (1u << (c2 & 7))) != 0;
            }
        }
    }

    float a1[3], a2[3];
    p1Fallback.ToArray(a1);
    p2.ToArray(a2);
    if (phs && bridge.in_phs) {
        return bridge.in_phs(bridge.user_data, a1, a2, true);
    }
    if (!phs && bridge.in_pvs) {
        return bridge.in_pvs(bridge.user_data, a1, a2, true);
    }
    return true;
}

bool VisRowCache::InVis(const bot_world_bridge_t &bridge,
                        const Vec3 &p1,
                        const Vec3 &p2,
                        bool phs,
                        bot_nav_stats_t *stats) {
    int32_t area1 = 0;
    int32_t c1 = -1;
    if (bridge.cluster_for_point && bridge.cluster_vis_row) {
        float a1[3];
        p1.ToArray(a1);
        c1 = bridge.cluster_for_point(bridge.user_data, a1, &area1);
    }
    return InVisFromCluster(bridge, c1, area1, p1, p2, phs, stats);
}

void BotSoundRing::Clear() {
    for (auto &e : entries_) {
        e = {};
        e.time = -100.0f;
    }
    head_ = 0;
    newestTime_ = -100.0f;
}

void BotSoundRing::Push(const bot_sound_event_t &ev, float now) {
    HeardSoundEntry entry{};
    entry.origin = Vec3{ev.origin};
    entry.entnum = ev.entnum;
    entry.time = now;

    const char *sname = ev.sound_name ? ev.sound_name : "";
    if (ContainsIgnoreCase(sname, "weapons/") || ContainsIgnoreCase(sname, "gun") ||
        ContainsIgnoreCase(sname, "rocket") || ContainsIgnoreCase(sname, "rail") ||
        ContainsIgnoreCase(sname, "shot") || ContainsIgnoreCase(sname, "blast")) {
        entry.isWeaponFire = true;
        entry.radius = 1280.0f;
        entry.priority = 3.0f;
    } else if (ContainsIgnoreCase(sname, "items/") || ContainsIgnoreCase(sname, "pkup") ||
               ContainsIgnoreCase(sname, "teleport") || ContainsIgnoreCase(sname, "armor") ||
               ContainsIgnoreCase(sname, "health")) {
        entry.isPickup = true;
        entry.radius = 840.0f;
        entry.priority = 2.0f;
    } else if (ContainsIgnoreCase(sname, "step") || ContainsIgnoreCase(sname, "land") ||
               ContainsIgnoreCase(sname, "jump") || ContainsIgnoreCase(sname, "pain")) {
        entry.radius = 640.0f;
        entry.priority = 1.6f;
    } else {
        entry.radius = 520.0f;
        entry.priority = 1.0f;
    }

    if (ev.volume > 0.0f) {
        entry.radius *= Clamp(ev.volume, 0.35f, 1.4f);
    }
    entries_[head_ % kCapacity] = entry;
    ++head_;
    if (now > newestTime_) {
        newestTime_ = now;
    }
}

bool CheckMultiPointVisibility(const bot_world_bridge_t &bridge,
                               const Vec3 &eyePos,
                               int32_t viewerEntnum,
                               const bot_entity_snapshot_t &target,
                               int32_t &losBudgetRemaining,
                               bot_nav_stats_t *stats,
                               Vec3 &outAimPoint) {
    if (!bridge.trace) {
        outAimPoint = Vec3{target.origin} + Vec3{0.0f, 0.0f, 8.0f};
        return true;
    }

    const Vec3 org{target.origin};
    const float zMin = (target.mins[2] < target.maxs[2]) ? target.mins[2] : kPlayerMinsZ;
    const float zMax = (target.mins[2] < target.maxs[2]) ? target.maxs[2] : (target.is_crouching ? kPlayerCrouchMaxsZ : kPlayerStandMaxsZ);
    const float halfW = (target.maxs[0] > 4.0f) ? (target.maxs[0] * 0.65f) : 10.0f;
    const float height = std::max(16.0f, zMax - zMin);

    /* Right vector orthogonal to viewer -> target line for inset shoulders/hips */
    const Vec3 toTarget = (org - eyePos).Normalized2D();
    const Vec3 right{-toTarget.y, toTarget.x, 0.0f};

    /* Cover-peeking probe order: chest -> head -> pelvis -> inset shoulders -> inset hips */
    const Vec3 probes[7] = {
        {org.x, org.y, org.z + zMin + height * 0.62f}, /* chest */
        {org.x, org.y, org.z + zMax - 5.0f},           /* head */
        {org.x, org.y, org.z + zMin + height * 0.38f}, /* pelvis */
        {org.x + right.x * halfW, org.y + right.y * halfW, org.z + zMin + height * 0.66f}, /* R shoulder */
        {org.x - right.x * halfW, org.y - right.y * halfW, org.z + zMin + height * 0.66f}, /* L shoulder */
        {org.x + right.x * halfW, org.y + right.y * halfW, org.z + zMin + height * 0.36f}, /* R hip */
        {org.x - right.x * halfW, org.y - right.y * halfW, org.z + zMin + height * 0.36f}, /* L hip */
    };

    float startArr[3];
    eyePos.ToArray(startArr);

    for (const Vec3 &pt : probes) {
        if (losBudgetRemaining <= 0) {
            return false;
        }
        --losBudgetRemaining;
        if (stats) {
            ++stats->los_traces;
        }

        float endArr[3];
        pt.ToArray(endArr);
        const bot_trace_t tr = bridge.trace(bridge.user_data, startArr, nullptr, nullptr, endArr,
                                            viewerEntnum, BOT_MASK_OPAQUE | BOT_CONTENTS_WINDOW);
        if (!tr.startsolid && (tr.fraction >= 0.98f || tr.entnum == target.entnum)) {
            outAimPoint = pt;
            return true;
        }
    }
    return false;
}

void UpdateBotPerception(BotAgent &bot,
                         const bot_world_bridge_t &bridge,
                         const EntityFrameCache &cache,
                         const bot_gamemode_info_t &mode,
                         VisRowCache &visCache,
                         const BotSoundRing &soundRing,
                         float now,
                         int32_t &losBudgetRemaining,
                         bot_nav_stats_t *stats) {
    if (bot.self.is_dead || bot.self.is_spectator) {
        bot.currentEnemyEnt = -1;
        return;
    }

    const Vec3 myOrigin{bot.self.origin};
    const Vec3 myEye = BotEyePos(bot.self);
    Vec3 myForward{};
    AngleVectors(bot.viewAngles, &myForward, nullptr, nullptr);
    const float fovCos = std::cos(bot.traits.fovHalfDeg * kDeg2Rad);

    /* 1. Detect incoming damage -> elevate attacker & ambush orientation */
    if (!bot.wasDead && bot.self.health < bot.prevHealth) {
        bot.lastDamageTime = now;
        if (bot.self.enemy_num > 0 && bot.self.enemy_num != bot.entnum) {
            bot.lastAttackerEnt = bot.self.enemy_num;
            if (const bot_entity_snapshot_t *atk = cache.Find(bot.lastAttackerEnt)) {
                bot.lastDamageDir = (Vec3{atk->origin} - myOrigin).Normalized();
            }
        }
    }

    /* 2. Collect candidate hostiles (players + monsters in coop/horde) */
    auto upsertEnemy = [&](int32_t entnum) -> EnemyMemorySlot * {
        for (uint32_t i = 0; i < bot.enemyCount; ++i) {
            if (bot.enemies[i].entnum == entnum) {
                return &bot.enemies[i];
            }
        }
        if (bot.enemyCount < kMaxTrackedEnemies) {
            EnemyMemorySlot &slot = bot.enemies[bot.enemyCount++];
            slot = {};
            slot.entnum = entnum;
            return &slot;
        }
        /* Replace stalest non-current slot */
        uint32_t replaceIdx = 0;
        float oldest = 1e30f;
        for (uint32_t i = 0; i < bot.enemyCount; ++i) {
            if (bot.enemies[i].entnum == bot.currentEnemyEnt) {
                continue;
            }
            if (bot.enemies[i].lastSeenTime < oldest) {
                oldest = bot.enemies[i].lastSeenTime;
                replaceIdx = i;
            }
        }
        EnemyMemorySlot &slot = bot.enemies[replaceIdx];
        slot = {};
        slot.entnum = entnum;
        return &slot;
    };

    auto findEnemy = [&](int32_t entnum) -> EnemyMemorySlot * {
        for (uint32_t i = 0; i < bot.enemyCount; ++i) {
            if (bot.enemies[i].entnum == entnum) {
                return &bot.enemies[i];
            }
        }
        return nullptr;
    };

    /* Mark all existing slots non-fresh before refresh */
    for (uint32_t i = 0; i < bot.enemyCount; ++i) {
        bot.enemies[i].losFresh = false;
    }

    /* Prioritize current enemy first for LOS trace budget, then round-robin others */
    std::array<int32_t, 64> candidateEnts{};
    uint32_t candCount = 0;
    int32_t prioEnt0 = -1;
    int32_t prioEnt1 = -1;

    if (bot.currentEnemyEnt > 0) {
        if (const bot_entity_snapshot_t *ce = cache.Find(bot.currentEnemyEnt)) {
            if (IsHostile(bot.self, *ce, mode)) {
                prioEnt0 = ce->entnum;
                candidateEnts[candCount++] = prioEnt0;
            }
        }
    }
    if (bot.lastAttackerEnt > 0 && bot.lastAttackerEnt != prioEnt0 && (now - bot.lastDamageTime) < 2.5f) {
        if (const bot_entity_snapshot_t *ae = cache.Find(bot.lastAttackerEnt)) {
            if (IsHostile(bot.self, *ae, mode)) {
                prioEnt1 = ae->entnum;
                candidateEnts[candCount++] = prioEnt1;
            }
        }
    }

    const size_t playerCount = cache.players.size();
    for (size_t k = 0; k < playerCount && candCount < candidateEnts.size(); ++k) {
        const size_t idx = (k + bot.losRoundRobin) % playerCount;
        const bot_entity_snapshot_t &p = cache.all[static_cast<size_t>(cache.players[idx])];
        if (p.entnum != prioEnt0 && p.entnum != prioEnt1 && IsHostile(bot.self, p, mode)) {
            candidateEnts[candCount++] = p.entnum;
        }
    }
    const size_t monCount = cache.monsters.size();
    for (size_t k = 0; k < monCount && candCount < candidateEnts.size(); ++k) {
        const size_t idx = (k + bot.losRoundRobin) % monCount;
        const bot_entity_snapshot_t &m = cache.all[static_cast<size_t>(cache.monsters[idx])];
        if (m.entnum != prioEnt0 && m.entnum != prioEnt1 && IsHostile(bot.self, m, mode)) {
            candidateEnts[candCount++] = m.entnum;
        }
    }
    ++bot.losRoundRobin;

    const float refreshInterval = 1.0f / std::max(4.0f, bot.traits.losRefreshHz);
    const float currentRefreshInterval = std::min(refreshInterval, 0.075f);
    int32_t myArea = 0;
    int32_t myCluster = -1;
    if (bridge.cluster_for_point && bridge.cluster_vis_row) {
        float eyeArr[3];
        myEye.ToArray(eyeArr);
        myCluster = bridge.cluster_for_point(bridge.user_data, eyeArr, &myArea);
    }

    for (uint32_t ci = 0; ci < candCount; ++ci) {
        const bot_entity_snapshot_t *target = cache.Find(candidateEnts[ci]);
        if (!target) {
            continue;
        }
        const Vec3 tPos{target->origin};
        const Vec3 delta = tPos - myEye;
        const float distSq = delta.LengthSq();
        if (distSq > 2600.0f * 2600.0f) {
            continue;
        }

        const bool isCurrent = (target->entnum == bot.currentEnemyEnt);
        const bool isRecentAttacker = (target->entnum == bot.lastAttackerEnt && (now - bot.lastDamageTime) < 2.0f);

        /* FOV gate (exempt close-range proximity < 128u or recent attacker) */
        const Vec3 dir = delta.Normalized();
        const float dot = myForward.Dot(dir);
        if (!isCurrent && !isRecentAttacker && distSq > 128.0f * 128.0f && dot < fovCos) {
            continue;
        }

        /* PVS gate via 64-slot vis row cache (reusing bot's precomputed eye cluster/area) */
        if (!visCache.InVisFromCluster(bridge, myCluster, myArea, myEye, tPos + Vec3{0.0f, 0.0f, 16.0f}, false, stats)) {
            continue;
        }

        EnemyMemorySlot *mem = findEnemy(target->entnum);
        const float minInterval = isCurrent ? currentRefreshInterval : refreshInterval;
        const bool needTrace = !mem || isRecentAttacker ||
                               (now - mem->lastLosCheckTime) >= minInterval;
        if (needTrace && losBudgetRemaining > 0) {
            Vec3 aimPt{};
            const bool vis = CheckMultiPointVisibility(bridge, myEye, bot.entnum, *target,
                                                       losBudgetRemaining, stats, aimPt);
            if (vis) {
                if (!mem) {
                    mem = upsertEnemy(target->entnum);
                }
                if (mem) {
                    mem->lastLosCheckTime = now;
                    if (!mem->losVisible) {
                        mem->firstDetectedTime = now;
                    }
                    mem->losVisible = true;
                    mem->losFresh = true;
                    mem->lastSeenPos = tPos;
                    mem->lastSeenVel = Vec3{target->velocity};
                    mem->visibleAimPoint = aimPt;
                    mem->lastSeenTime = now;
                    mem->lastHealth = static_cast<float>(target->health > 0 ? target->health : 100);
                    mem->hasQuad = target->has_quad;
                    mem->isMonster = (target->categories & BOT_ENTCAT_MONSTER) != 0;
                    mem->onGround = target->on_ground;
                }
            } else if (mem) {
                mem->lastLosCheckTime = now;
                mem->losVisible = false;
                mem->losFresh = false;
            }
        } else if (mem) {
            if (!needTrace && mem->losVisible && (now - mem->lastLosCheckTime) < minInterval) {
                /* Within the scheduled LOS refresh interval (not budget-starved):
                 * preserve losFresh so non-explosive weapons do not drop fire between ticks. */
                mem->losFresh = true;
            } else if (mem->losVisible && (now - mem->lastSeenTime) > 0.65f) {
                /* Cached LOS sustains awareness (<0.65s) when budget-starved, never blind fire */
                mem->losVisible = false;
            }
        }
    }

    /* 3. Hearing: scan recent sounds within hearingRange & PHS (skip ring if quiet) */
    if ((now - soundRing.NewestTime()) <= 1.25f) {
        for (const HeardSoundEntry &s : soundRing.Entries()) {
            if ((now - s.time) > 1.25f || s.entnum == bot.entnum) {
                continue;
            }
            const float maxDist = std::min(s.radius, bot.traits.hearingRange);
            const float dSq = DistSq(myOrigin, s.origin);
            if (dSq > maxDist * maxDist) {
                continue;
            }
            if (s.entnum > 0) {
                if (const bot_entity_snapshot_t *src = cache.Find(s.entnum)) {
                    if (IsTeammate(bot.self, *src, mode)) {
                        continue;
                    }
                }
            }
            if (!visCache.InVisFromCluster(bridge, myCluster, myArea, myEye, s.origin, true, stats)) {
                continue;
            }
            const float distFactor = 1.0f - std::sqrt(dSq) / std::max(64.0f, maxDist);
            const float score = s.priority * (0.4f + 0.6f * distFactor);
            if ((now - bot.heardTime) > 1.5f || score >= bot.heardPriority) {
                /* Add realistic directional fuzz based on distance so hearing never acts like wallhack */
                const float fuzz = 24.0f + std::sqrt(dSq) * 0.08f;
                bot.heardOrigin = s.origin + Vec3{bot.rng.NextSigned() * fuzz,
                                                  bot.rng.NextSigned() * fuzz,
                                                  0.0f};
                bot.heardTime = now;
                bot.heardPriority = score;
            }
        }
    }

    /* 4. Prune dead/stale slots and choose highest-threat enemy */
    uint32_t writeIdx = 0;
    int32_t bestEnt = -1;
    float bestThreat = -1.0f;

    for (uint32_t i = 0; i < bot.enemyCount; ++i) {
        EnemyMemorySlot &m = bot.enemies[i];
        const bot_entity_snapshot_t *snap = cache.Find(m.entnum);
        if (!snap || !IsHostile(bot.self, *snap, mode) || (now - m.lastSeenTime) > 6.0f) {
            continue;
        }
        if (m.losVisible && (now - m.lastSeenTime) > 0.65f) {
            m.losVisible = false;
        }

        const float dist = std::max(32.0f, Dist(myOrigin, m.lastSeenPos));
        float threat = 1000.0f / (dist + 120.0f);
        if (m.losFresh) {
            threat *= 2.4f;
        } else if (m.losVisible) {
            threat *= 1.5f;
        } else {
            threat *= 0.45f;
        }
        if (m.entnum == bot.lastAttackerEnt && (now - bot.lastDamageTime) < 2.2f) {
            threat *= 1.85f;
        }
        if (m.hasQuad) {
            threat *= 1.50f;
        }
        if (m.entnum == bot.currentEnemyEnt) {
            threat *= 1.18f; /* hysteresis against target thrashing */
        }
        m.threatScore = threat;

        if (writeIdx != i) {
            bot.enemies[writeIdx] = m;
        }
        if (threat > bestThreat) {
            bestThreat = threat;
            bestEnt = bot.enemies[writeIdx].entnum;
        }
        ++writeIdx;
    }
    bot.enemyCount = writeIdx;

    if (bestEnt != bot.currentEnemyEnt) {
        bot.currentEnemyEnt = bestEnt;
        bot.targetAcquireTime = now;
        /* Peripheral-angle reaction penalty when newly spotting an off-axis enemy */
        float extraDelay = 0.0f;
        if (bestEnt > 0) {
            for (uint32_t i = 0; i < bot.enemyCount; ++i) {
                if (bot.enemies[i].entnum == bestEnt) {
                    const Vec3 dir = (bot.enemies[i].lastSeenPos - myEye).Normalized();
                    const float cosAng = Clamp(myForward.Dot(dir), -1.0f, 1.0f);
                    const float offDeg = std::acos(cosAng) * kRad2Deg;
                    if (offDeg > 35.0f) {
                        extraDelay = bot.traits.peripheralPenalty * Clamp((offDeg - 35.0f) / 90.0f, 0.0f, 1.0f);
                    }
                    break;
                }
            }
        }
        bot.reactionReadyTime = now + bot.traits.reactionTime + extraDelay;
        bot.inFireConeTime = 0.0f;
    }
}

} // namespace fntech2::bot
