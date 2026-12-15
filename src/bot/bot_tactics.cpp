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

#include "bot_tactics.hpp"
#include "bot_combat.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace fntech2::bot {

namespace {

constexpr size_t kMaxItemCandidates = 96;

const EnemyMemorySlot *FindCurrentEnemy(const BotAgent &bot) {
    if (bot.currentEnemyEnt <= 0) {
        return nullptr;
    }
    for (uint32_t i = 0; i < bot.enemyCount; ++i) {
        if (bot.enemies[i].entnum == bot.currentEnemyEnt) {
            return &bot.enemies[i];
        }
    }
    return nullptr;
}

NavQueryFilter BuildBotFilter(const BotAgent &bot, bool allowHazards = false) {
    NavQueryFilter f{};
    f.pathFlags = BOT_PFLAG_WALK | BOT_PFLAG_WALK_OFF_LEDGE |
                  BOT_PFLAG_LONG_JUMP | BOT_PFLAG_BARRIER_JUMP |
                  BOT_PFLAG_ELEVATOR | BOT_PFLAG_WATER;
    f.allowStrafeJump = (bot.traits.strafeJumpSkill >= 0.45f);
    f.avoidHazards = !allowHazards;
    f.maxDropHeight = (bot.self.health < 45) ? 160.0f : 320.0f;
    return f;
}

bool PlanPathTo(BotAgent &bot,
                const NavGraph &graph,
                NavQueryEngine &query,
                const bot_world_bridge_t &bridge,
                const Vec3 &goal,
                float arriveDist,
                int32_t &searchBudgetRemaining,
                bot_nav_stats_t *stats,
                bool allowHazards = false) {
    if (!graph.Ready()) {
        return false;
    }
    if (searchBudgetRemaining <= 0) {
        bot.needsPathSearch = true;
        return false;
    }
    --searchBudgetRemaining;
    bot.needsPathSearch = false;

    const NavQueryFilter filter = BuildBotFilter(bot, allowHazards);
    const bool ok = query.FindPath(graph, bridge, Vec3{bot.self.origin}, goal, filter,
                                   160.0f, 64.0f, 128.0f, arriveDist, stats, bot.path);
    if (ok && bot.path.Valid()) {
        bot.waypointIdx = 0;
        return true;
    }
    bot.path.Clear();
    bot.waypointIdx = 0;
    return false;
}

} // namespace

float ScoreItemDesire(const bot_entity_snapshot_t &botSnap,
                      const bot_entity_snapshot_t &item,
                      const BotTraits &traits,
                      const WeaponCatalog &weapons,
                      const bot_gamemode_info_t &mode,
                      float secondsUntilRespawn) {
    if (secondsUntilRespawn > 0.0f) {
        /* Witnessed major-item respawn timing: skilled bots approach ~4..7s before spawn */
        const float lookahead = 2.0f + traits.itemTimingSkill * 7.0f;
        if (secondsUntilRespawn > lookahead || traits.itemTimingSkill < 0.20f) {
            return 0.0f;
        }
    }

    const uint32_t cat = item.categories;
    float weight = 0.0f;

    const float maxHp = static_cast<float>(botSnap.max_health > 0 ? botSnap.max_health : 100);
    const float hpRatio = Clamp(static_cast<float>(botSnap.health) / maxHp, 0.0f, 1.5f);

    if (cat & BOT_ENTCAT_POWERUP) {
        weight += 240.0f;
    }
    if (cat & BOT_ENTCAT_HEALTH) {
        if (hpRatio < 0.35f) {
            weight += 220.0f;
        } else if (hpRatio < 0.75f) {
            weight += 120.0f * (1.0f - hpRatio);
        } else if (cat & BOT_ENTCAT_POWERUP) {
            weight += 140.0f; /* Megahealth overstack */
        }
    }
    if (cat & BOT_ENTCAT_ARMOR) {
        if (botSnap.armor_value < 40) {
            weight += 165.0f;
        } else if (botSnap.armor_value < 120) {
            weight += 95.0f;
        } else if (botSnap.armor_value < 180) {
            weight += 35.0f;
        }
    }
    if (cat & BOT_ENTCAT_WEAPON) {
        const WeaponKind wk = item.classname ? weapons.FromClassname(item.classname)
                                             : weapons.FromWeaponItemId(item.item_id);
        if (wk != WeaponKind::None) {
            const WeaponSpec &spec = weapons.Spec(wk);
            const bool owned = weapons.HasWeaponAndAmmo(botSnap, wk, mode.is_rerelease,
                                                        (mode.dmflags & BOT_DMFLAG_INFINITE_AMMO) != 0);
            const float bias = traits.weaponBias[static_cast<size_t>(wk)];
            if (!owned) {
                weight += (85.0f + spec.basePower * 75.0f) * bias;
            } else {
                const int32_t ammo = weapons.AmmoCountFor(botSnap, wk);
                if (ammo < spec.ammoPerShot * 8) {
                    weight += 55.0f * bias;
                }
            }
        } else {
            weight += 70.0f;
        }
    }
    if ((cat & BOT_ENTCAT_AMMO) && !(cat & BOT_ENTCAT_WEAPON)) {
        if (botSnap.ammo_current < 15) {
            weight += 75.0f;
        } else if (botSnap.ammo_current < 40) {
            weight += 30.0f;
        }
    }

    if (secondsUntilRespawn > 0.0f) {
        /* Scale by itemTimingSkill and urgency as respawn approaches */
        weight *= traits.itemTimingSkill * Clamp(1.1f - secondsUntilRespawn * 0.08f, 0.35f, 1.0f);
    }

    return weight * (0.45f + 0.55f * traits.itemFocus);
}

void UpdateBotTactics(BotAgent &bot,
                      const NavGraph &graph,
                      NavQueryEngine &query,
                      const bot_world_bridge_t &bridge,
                      const EntityFrameCache &cache,
                      const WeaponCatalog &weapons,
                      const bot_gamemode_info_t &mode,
                      const BotObjective::TeamRoleAssignment *roleAssign,
                      ItemRespawnTracker &itemTracker,
                      float now,
                      int32_t &searchBudgetRemaining,
                      bot_nav_stats_t *stats) {
    if (!graph.Ready() || bot.self.is_dead || bot.self.is_spectator) {
        return;
    }

    const Vec3 origin{bot.self.origin};

    /* Check if bot is currently standing in lava/slime or drowning underwater */
    uint32_t curContents = 0u;
    if (bridge.point_contents) {
        float foot[3] = {origin.x, origin.y, origin.z - 12.0f};
        curContents = bridge.point_contents(bridge.user_data, foot);
    }
    const bool inHazard = (curContents & BOT_MASK_HAZARD) != 0;
    const bool drowning = (bot.self.waterlevel >= 3) && (now - bot.submergedSince) > 7.5f;

    /* ========== Priority 1: Emergency Survival (escape lava/slime / surface for breath) ========== */
    if (inHazard || drowning) {
        bot.goalType = BotGoalType::EmergencyEscape;
        if (!bot.path.Valid() || now >= bot.nextReplanTime) {
            const int32_t safePoly = graph.FindNearestNode(origin, 560.0f, 64.0f, 256.0f, BOT_PFLAG_WALK, false);
            if (safePoly >= 0) {
                bot.goalPos = graph.NodePosition(safePoly);
                bot.goalNode = safePoly;
                bot.goalEnt = -1;
                bot.nextReplanTime = now + 0.5f;
                PlanPathTo(bot, graph, query, bridge, bot.goalPos, 24.0f, searchBudgetRemaining, stats, true);
                return;
            }
            /* Fallback: aim upward to surface / nearest ledge */
            bot.goalPos = origin + Vec3{0.0f, 0.0f, 128.0f};
            bot.goalNode = -1;
            bot.goalEnt = -1;
            bot.nextReplanTime = now + 0.35f;
        }
        return;
    }

    /* ========== Priority 2: Scripted Game-API Orders (MoveToPoint / FollowActor) ========== */
    if (bot.scriptedMode == ScriptedGoalMode::MoveToPoint) {
        bot.goalType = BotGoalType::ScriptedPoint;
        bot.goalPos = bot.scriptedPoint;
        bot.goalEnt = -1;
        if (!bot.path.Valid() || bot.waypointIdx >= bot.path.waypoints.size() || now >= bot.nextReplanTime) {
            bot.nextReplanTime = now + 0.75f;
            PlanPathTo(bot, graph, query, bridge, bot.goalPos, bot.scriptedTolerance, searchBudgetRemaining, stats);
        }
        return;
    }
    if (bot.scriptedMode == ScriptedGoalMode::FollowActor) {
        if (const bot_entity_snapshot_t *actor = cache.Find(bot.scriptedActorEnt)) {
            bot.goalType = BotGoalType::ScriptedFollow;
            bot.goalPos = Vec3{actor->origin};
            bot.goalEnt = actor->entnum;
            if (!bot.path.Valid() || Dist(bot.goalPos, bot.path.waypoints.empty() ? origin : bot.path.waypoints.back().pos) > 96.0f ||
                now >= bot.nextReplanTime) {
                bot.nextReplanTime = now + 0.65f;
                PlanPathTo(bot, graph, query, bridge, bot.goalPos, 72.0f, searchBudgetRemaining, stats);
            }
            return;
        }
        bot.scriptedMode = ScriptedGoalMode::None;
    }

    /* ========== Priority 3: Team Objective (Stateless BotObjective assignment) ========== */
    if (roleAssign && roleAssign->role != BotTeamRole::Free) {
        bot.teamRole = roleAssign->role;
        const bool needNewPath = (bot.goalType != BotGoalType::TeamObjective) ||
                                 !bot.path.Valid() ||
                                 bot.waypointIdx >= bot.path.waypoints.size() ||
                                 Dist(bot.goalPos, roleAssign->targetPos) > 96.0f ||
                                 now >= bot.nextReplanTime;
        bot.goalType = BotGoalType::TeamObjective;
        bot.goalPos = roleAssign->targetPos;
        bot.goalEnt = roleAssign->targetEnt;
        if (needNewPath) {
            bot.nextReplanTime = now + 0.90f;
            PlanPathTo(bot, graph, query, bridge, bot.goalPos, 48.0f, searchBudgetRemaining, stats);
        }
        return;
    }
    bot.teamRole = BotTeamRole::Free;

    /* Compute current combat advantage if engaged */
    const EnemyMemorySlot *enemy = FindCurrentEnemy(bot);
    const bool activeCombat = (enemy != nullptr && (now - enemy->lastSeenTime) < 2.2f);
    if (activeCombat) {
        bot.combatAdvantage = BotCombat::ComputeCombatAdvantage(bot.self, *enemy, bot.desiredWeapon, weapons);
    } else {
        bot.combatAdvantage = 0.0f;
    }

    const float maxHp = static_cast<float>(bot.self.max_health > 0 ? bot.self.max_health : 100);
    const float hpRatio = static_cast<float>(bot.self.health) / maxHp;
    const bool wantsRetreat = activeCombat &&
                              (bot.combatAdvantage < -0.25f || hpRatio <= bot.traits.retreatHealthRatio);

    /* Keep existing valid goal if not expired, still available, and not superseded */
    const bool pathDone = !bot.path.Valid() || bot.waypointIdx >= bot.path.waypoints.size();
    bool currentGoalValid = !pathDone && now < bot.goalExpireTime && !bot.needsPathSearch;
    if (currentGoalValid && bot.goalType == BotGoalType::ItemControl && bot.goalEnt > 0) {
        if (const bot_entity_snapshot_t *it = cache.Find(bot.goalEnt)) {
            const float respawnS = itemTracker.SecondsUntilRespawn(it->entnum, now);
            if ((it->is_hidden || it->solid == 0) && respawnS < 0.0f) {
                currentGoalValid = false; /* picked up by someone else */
            }
        } else {
            currentGoalValid = false;
        }
    }
    if (wantsRetreat && bot.goalType != BotGoalType::CombatRetreat) {
        currentGoalValid = false;
    }
    if (currentGoalValid && now < bot.nextReplanTime) {
        return;
    }
    if (now < bot.replanCooldownUntil && !wantsRetreat) {
        return;
    }
    if (searchBudgetRemaining <= 0) {
        bot.needsPathSearch = true;
        return;
    }

    const int32_t startNode = graph.FindNearestNode(origin, 144.0f, 64.0f, 128.0f,
                                                    BOT_PFLAG_WALK | BOT_PFLAG_WATER, false);
    if (startNode < 0) {
        bot.replanCooldownUntil = now + 0.50f;
        return;
    }

    /* ========== Priority 4 & 5: Single-Source Cost-Field Item Control & Combat Retreat ==========
     * Evaluates ALL reachable items in ONE Dijkstra search with branch-and-bound early exit:
     *   score = weight / (routeCost + extraCost)
     */
    std::array<NavCostCandidate, kMaxItemCandidates> cands{};
    std::array<int32_t, kMaxItemCandidates> candEnts{};
    std::array<Vec3, kMaxItemCandidates> candPos{};
    size_t candCount = 0;

    for (int32_t idx : cache.items) {
        if (candCount >= kMaxItemCandidates) {
            break;
        }
        const bot_entity_snapshot_t &item = cache.all[static_cast<size_t>(idx)];
        const bool avail = !item.is_hidden && item.modelindex > 0 && item.solid != 0;
        const float respawnS = avail ? 0.0f : itemTracker.SecondsUntilRespawn(item.entnum, now);
        if (!avail && respawnS <= 0.0f) {
            continue;
        }

        /* When retreating from combat, strongly prioritize health & armor away from enemy */
        if (wantsRetreat && !(item.categories & (BOT_ENTCAT_HEALTH | BOT_ENTCAT_ARMOR | BOT_ENTCAT_POWERUP))) {
            continue;
        }

        float weight = ScoreItemDesire(bot.self, item, bot.traits, weapons, mode, respawnS);
        if (weight <= 5.0f) {
            continue;
        }

        const Vec3 iPos{item.origin};
        if (wantsRetreat && enemy) {
            /* Prefer items that move us farther from the enemy */
            const float curD = Dist2D(origin, enemy->lastSeenPos);
            const float newD = Dist2D(iPos, enemy->lastSeenPos);
            if (newD < curD - 64.0f) {
                weight *= 0.35f;
            } else {
                weight *= 1.45f;
            }
        }

        /* Teammate deconfliction: penalize items a teammate is already right next to */
        if (mode.teamplay || mode.ctf || mode.coop || mode.horde) {
            for (int32_t pidx : cache.players) {
                const bot_entity_snapshot_t &mate = cache.all[static_cast<size_t>(pidx)];
                if (IsTeammate(bot.self, mate, mode) && !mate.is_dead) {
                    if (Dist2DSq(Vec3{mate.origin}, iPos) < 120.0f * 120.0f &&
                        Dist2DSq(Vec3{mate.origin}, iPos) < Dist2DSq(origin, iPos)) {
                        weight *= 0.25f;
                        break;
                    }
                }
            }
        }

        int32_t node = -1;
        if (item.entnum >= 0 && item.entnum < BOT_MAX_EDICTS) {
            CachedItemNode &cached = itemTracker.cachedNodeByEnt[static_cast<size_t>(item.entnum)];
            if (cached.node == -2 || DistSq(cached.pos, iPos) > 16.0f * 16.0f) {
                cached.pos = iPos;
                cached.node = graph.FindNearestNode(iPos, 96.0f, 48.0f, 96.0f, BOT_PFLAG_WALK, false);
            }
            node = cached.node;
        } else {
            node = graph.FindNearestNode(iPos, 96.0f, 48.0f, 96.0f, BOT_PFLAG_WALK, false);
        }
        if (node < 0) {
            continue;
        }

        /* O(1) directed reachability quick-reject before cost field */
        if (!graph.CanPossiblyReach(startNode, node)) {
            if (stats) {
                ++stats->quick_rejects;
            }
            continue;
        }

        const size_t ci = candCount++;
        cands[ci].node = node;
        cands[ci].userTag = static_cast<int32_t>(ci);
        cands[ci].weight = weight;
        cands[ci].extraCost = 140.0f + respawnS * 120.0f;
        candEnts[ci] = item.entnum;
        candPos[ci] = iPos;
    }

    if (candCount > 0) {
        const NavQueryFilter filter = BuildBotFilter(bot);
        NavCandidateResult bestItem{};
        if (searchBudgetRemaining > 0) {
            --searchBudgetRemaining;
        }
        bot.replanCooldownUntil = now + 0.35f;
        if (query.SelectBestCandidate(graph, startNode, filter, cands.data(), candCount,
                                      wantsRetreat ? 2200.0f : 1800.0f, stats, bestItem) &&
            bestItem.candidateIndex >= 0 && bestItem.userTag >= 0 &&
            static_cast<size_t>(bestItem.userTag) < candCount) {
            /* Decide whether item control beats combat pursuit */
            const bool takeItem = wantsRetreat || !activeCombat ||
                                  (bestItem.score > 0.30f * (1.25f - bot.traits.aggression * 0.5f));
            if (takeItem) {
                const size_t ci = static_cast<size_t>(bestItem.userTag);
                bot.goalType = wantsRetreat ? BotGoalType::CombatRetreat : BotGoalType::ItemControl;
                bot.goalEnt = candEnts[ci];
                bot.goalPos = candPos[ci];
                bot.goalNode = bestItem.node;
                bot.goalExpireTime = now + 8.0f;
                bot.nextReplanTime = now + 1.1f;
                if (query.ReconstructLastCandidatePath(graph, bridge, origin, startNode,
                                                       bot.goalPos, bestItem.node, filter, bot.path)) {
                    bot.waypointIdx = (bot.path.waypoints.size() > 1 && Dist2D(origin, bot.path.waypoints[0].pos) < 32.0f) ? 1u : 0u;
                    bot.needsPathSearch = false;
                    return;
                }
                if (PlanPathTo(bot, graph, query, bridge, bot.goalPos, 32.0f, searchBudgetRemaining, stats)) {
                    return;
                }
            }
        }
    }

    /* ========== Priority 6: Combat Positioning (pursue or maintain style-preferred range) ========== */
    if (activeCombat && enemy) {
        const float dist = Dist2D(origin, enemy->lastSeenPos);
        const float pref = bot.traits.combatPreferredRange;

        if (!enemy->losVisible || dist > pref * 1.25f) {
            /* Advance toward enemy's last seen position */
            bot.goalType = BotGoalType::CombatPosition;
            bot.goalPos = enemy->lastSeenPos;
            bot.goalEnt = enemy->entnum;
            bot.goalExpireTime = now + 3.5f;
            bot.nextReplanTime = now + 0.85f;
            if (PlanPathTo(bot, graph, query, bridge, bot.goalPos, 64.0f, searchBudgetRemaining, stats)) {
                return;
            }
        } else if (dist < pref * 0.55f && bot.traits.aggression < 0.72f) {
            /* Back off toward a reachable nearby poly farther from enemy */
            const Vec3 away = (origin - enemy->lastSeenPos).Normalized2D();
            const Vec3 retreatTarget = origin + away * 240.0f;
            const int32_t retreatPoly = graph.FindNearestNode(retreatTarget, 160.0f, 64.0f, 96.0f, BOT_PFLAG_WALK, false);
            if (retreatPoly >= 0 && graph.CanPossiblyReach(startNode, retreatPoly)) {
                bot.goalType = BotGoalType::CombatPosition;
                bot.goalPos = graph.NodePosition(retreatPoly);
                bot.goalNode = retreatPoly;
                bot.goalEnt = -1;
                bot.goalExpireTime = now + 2.5f;
                bot.nextReplanTime = now + 0.85f;
                if (PlanPathTo(bot, graph, query, bridge, bot.goalPos, 40.0f, searchBudgetRemaining, stats)) {
                    return;
                }
            }
        }
    }

    /* ========== Priority 6b: Co-op & Horde active monster hunt ========== */
    if ((mode.coop || mode.horde) && !activeCombat && !cache.monsters.empty()) {
        int32_t nearestMonEnt = -1;
        Vec3 nearestMonPos{};
        float nearestDistSq = 1e30f;
        for (int32_t midx : cache.monsters) {
            const bot_entity_snapshot_t &m = cache.all[static_cast<size_t>(midx)];
            if (!IsHostile(bot.self, m, mode)) {
                continue;
            }
            const float dSq = DistSq(origin, Vec3{m.origin});
            if (dSq < nearestDistSq) {
                nearestDistSq = dSq;
                nearestMonEnt = m.entnum;
                nearestMonPos = Vec3{m.origin};
            }
        }
        if (nearestMonEnt > 0 && nearestDistSq < 2200.0f * 2200.0f) {
            const int32_t monNode = graph.FindNearestNode(nearestMonPos, 160.0f, 64.0f, 128.0f, BOT_PFLAG_WALK, false);
            if (monNode >= 0 && graph.CanPossiblyReach(startNode, monNode)) {
                bot.goalType = BotGoalType::CombatPosition;
                bot.goalPos = graph.NodePosition(monNode);
                bot.goalNode = monNode;
                bot.goalEnt = nearestMonEnt;
                bot.goalExpireTime = now + 4.5f;
                bot.nextReplanTime = now + 1.0f;
                if (PlanPathTo(bot, graph, query, bridge, bot.goalPos, 96.0f, searchBudgetRemaining, stats)) {
                    return;
                }
            }
        }
    }

    /* ========== Priority 7: Investigate Recent Heard Sound ========== */
    if ((now - bot.heardTime) < 2.2f && bot.heardPriority >= 2.0f &&
        Dist2D(origin, bot.heardOrigin) > 120.0f) {
        const int32_t heardNode = graph.FindNearestNode(bot.heardOrigin, 128.0f, 64.0f, 96.0f, BOT_PFLAG_WALK, false);
        if (heardNode >= 0 && graph.CanPossiblyReach(startNode, heardNode)) {
            bot.goalType = BotGoalType::Roam;
            bot.goalPos = graph.NodePosition(heardNode);
            bot.goalNode = heardNode;
            bot.goalEnt = -1;
            bot.goalExpireTime = now + 5.0f;
            bot.nextReplanTime = now + 1.0f;
            if (PlanPathTo(bot, graph, query, bridge, bot.goalPos, 48.0f, searchBudgetRemaining, stats)) {
                return;
            }
        }
    }

    /* ========== Priority 8: Novelty-Weighted Roaming ========== */
    const int32_t polyCount = graph.GroundNodeCount();
    if (polyCount > 0) {
        int32_t bestRoamNode = -1;
        float bestRoamScore = -1e9f;

        /* Sample up to 16 random candidate ground polys and score by novelty + reachability + distance */
        for (int attempt = 0; attempt < 16; ++attempt) {
            const int32_t cand = static_cast<int32_t>(bot.rng.Uniform(static_cast<uint32_t>(polyCount)));
            const NavPoly &poly = graph.Ground().polys[static_cast<size_t>(cand)];
            if (poly.flags & (kPolyFlagLava | kPolyFlagSlime)) {
                continue;
            }
            if (!graph.CanPossiblyReach(startNode, cand)) {
                continue;
            }
            const float d = Dist(origin, poly.center);
            if (d < 160.0f) {
                continue;
            }
            float score = 100.0f - std::fabs(d - 640.0f) * 0.12f - poly.rimPenalty * 40.0f;
            if (bot.IsRecentNode(cand)) {
                score -= 120.0f; /* novelty penalty */
            }
            if (score > bestRoamScore) {
                bestRoamScore = score;
                bestRoamNode = cand;
            }
        }

        if (bestRoamNode >= 0) {
            bot.goalType = BotGoalType::Roam;
            bot.goalPos = graph.NodePosition(bestRoamNode);
            bot.goalNode = bestRoamNode;
            bot.goalEnt = -1;
            bot.goalExpireTime = now + 10.0f * (0.6f + 0.8f * bot.traits.roamPatience);
            bot.nextReplanTime = now + 1.25f;
            bot.replanCooldownUntil = now + 0.45f;
            PlanPathTo(bot, graph, query, bridge, bot.goalPos, 40.0f, searchBudgetRemaining, stats);
            return;
        }
    }
    bot.replanCooldownUntil = now + 0.55f;
}

} // namespace fntech2::bot
