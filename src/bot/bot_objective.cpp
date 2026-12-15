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

#include "bot_objective.hpp"

#include <algorithm>
#include <cstring>

namespace fntech2::bot::BotObjective {

namespace {

/* EF_FLAG1 = BIT(18), EF_FLAG2 = BIT(19) from inc/shared/shared.h */
constexpr uint64_t kEfFlag1 = (1ULL << 18);
constexpr uint64_t kEfFlag2 = (1ULL << 19);

bool StartsWithI(const char *s, const char *prefix) {
    if (!s || !prefix) {
        return false;
    }
    while (*prefix) {
        char a = *s++;
        char b = *prefix++;
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

/* Deterministically pick the closest unassigned living bot on `team` to `target` */
int32_t PickClosestFree(const TeamBotDesc *bots,
                        const TeamRoleAssignment *assigns,
                        size_t count,
                        int32_t team,
                        const Vec3 &target) {
    int32_t bestIdx = -1;
    float bestScore = 1e30f;

    for (size_t i = 0; i < count; ++i) {
        if (!bots[i].alive || bots[i].frozen || bots[i].team != team) {
            continue;
        }
        if (assigns[i].role != BotTeamRole::Free) {
            continue;
        }
        const float dist = Dist(bots[i].origin, target);
        /* Weight slightly by objectiveFocus so objective-minded bots take roles first */
        const float score = dist / std::max(0.35f, bots[i].objectiveFocus);
        if (score < bestScore - 1e-3f ||
            (std::fabs(score - bestScore) <= 1e-3f &&
             (bestIdx < 0 || bots[i].botSlot < bots[static_cast<size_t>(bestIdx)].botSlot))) {
            bestScore = score;
            bestIdx = static_cast<int32_t>(i);
        }
    }
    return bestIdx;
}

} // namespace

void InspectCtfFlags(const EntityFrameCache &cache,
                     FlagInfo &redFlag,
                     FlagInfo &blueFlag) {
    /* Preserve discovered home base positions across frames if already known */
    const Vec3 prevRedHome = redFlag.homePos;
    const Vec3 prevBlueHome = blueFlag.homePos;
    const bool hadRedHome = redFlag.present;
    const bool hadBlueHome = blueFlag.present;

    redFlag = {};
    blueFlag = {};
    redFlag.atBase = false;
    blueFlag.atBase = false;
    if (hadRedHome) {
        redFlag.homePos = prevRedHome;
        redFlag.present = true;
    }
    if (hadBlueHome) {
        blueFlag.homePos = prevBlueHome;
        blueFlag.present = true;
    }

    bool sawVisibleRed = false;
    bool sawVisibleBlue = false;

    for (int32_t idx : cache.objectives) {
        const bot_entity_snapshot_t &e = cache.all[static_cast<size_t>(idx)];
        const bool isRed = (e.classname && (StartsWithI(e.classname, "item_flag_team1") ||
                                            StartsWithI(e.classname, "item_flag_team_red") ||
                                            StartsWithI(e.classname, "team_CTF_redflag"))) ||
                           (e.effects & kEfFlag1) != 0;
        const bool isBlue = (e.classname && (StartsWithI(e.classname, "item_flag_team2") ||
                                             StartsWithI(e.classname, "item_flag_team_blue") ||
                                             StartsWithI(e.classname, "team_CTF_blueflag"))) ||
                            (e.effects & kEfFlag2) != 0;
        if (!isRed && !isBlue) {
            continue;
        }
        FlagInfo &f = isRed ? redFlag : blueFlag;
        bool &sawVisible = isRed ? sawVisibleRed : sawVisibleBlue;
        const Vec3 ePos{e.origin};
        const bool visibleWorldFlag = !e.is_hidden && e.solid != 0 && e.modelindex > 0;

        f.present = true;
        if (e.spawnflags == 0 && f.homePos.LengthSq() < 1.0f) {
            f.homePos = ePos;
        }
        if (visibleWorldFlag) {
            sawVisible = true;
            f.entnum = e.entnum;
            f.pos = ePos;
            if (f.homePos.LengthSq() > 1.0f && Dist(f.pos, f.homePos) > 48.0f) {
                f.dropped = true;
                f.atBase = false;
            } else {
                f.atBase = true;
                f.dropped = false;
                f.homePos = f.pos;
            }
        } else if (!sawVisible) {
            /* Do not overwrite a visible dropped flag with a hidden base stand entity */
            f.entnum = e.entnum;
            f.pos = ePos;
        }
    }

    /* Check players carrying EF_FLAG1 (red) or EF_FLAG2 (blue) */
    for (int32_t idx : cache.players) {
        const bot_entity_snapshot_t &p = cache.all[static_cast<size_t>(idx)];
        if (p.is_dead || p.is_spectator) {
            continue;
        }
        if (p.effects & kEfFlag1) {
            redFlag.present = true;
            redFlag.carried = true;
            redFlag.atBase = false;
            redFlag.dropped = false;
            redFlag.carrierEnt = p.entnum;
            redFlag.pos = Vec3{p.origin};
        }
        if (p.effects & kEfFlag2) {
            blueFlag.present = true;
            blueFlag.carried = true;
            blueFlag.atBase = false;
            blueFlag.dropped = false;
            blueFlag.carrierEnt = p.entnum;
            blueFlag.pos = Vec3{p.origin};
        }
    }
}

void AssignTeamRoles(const TeamBotDesc *bots,
                     size_t botCount,
                     const EntityFrameCache &cache,
                     const bot_gamemode_info_t &mode,
                     const FlagInfo &redFlag,
                     const FlagInfo &blueFlag,
                     TeamRoleAssignment *outAssignments) {
    if (!bots || !outAssignments || botCount == 0) {
        return;
    }

    for (size_t i = 0; i < botCount; ++i) {
        outAssignments[i] = {};
        outAssignments[i].botSlot = bots[i].botSlot;
        outAssignments[i].role = BotTeamRole::Free;
    }

    /* 1. Capture The Flag (CTF) deterministic allocation per team */
    if (mode.ctf && (redFlag.present || blueFlag.present)) {
        for (int32_t team = 1; team <= 2; ++team) {
            const FlagInfo &ownFlag = (team == 1) ? redFlag : blueFlag;
            const FlagInfo &enemyFlag = (team == 1) ? blueFlag : redFlag;

            /* Count living bots on this team */
            size_t teamAlive = 0;
            for (size_t i = 0; i < botCount; ++i) {
                if (bots[i].alive && bots[i].team == team) {
                    ++teamAlive;
                }
            }
            if (teamAlive == 0) {
                continue;
            }

            /* Step A: Our flag carrier ALWAYS captures toward home base */
            int32_t friendlyCarrierEnt = -1;
            Vec3 friendlyCarrierPos{};
            for (size_t i = 0; i < botCount; ++i) {
                if (bots[i].alive && bots[i].team == team && bots[i].carryingFlag) {
                    outAssignments[i].role = BotTeamRole::CaptureFlag;
                    outAssignments[i].targetPos = ownFlag.homePos;
                    outAssignments[i].targetEnt = ownFlag.entnum;
                    friendlyCarrierEnt = bots[i].entnum;
                    friendlyCarrierPos = bots[i].origin;
                }
            }
            if (friendlyCarrierEnt < 0 && enemyFlag.carried && enemyFlag.carrierEnt > 0) {
                /* Human teammate might be carrying enemy flag */
                friendlyCarrierEnt = enemyFlag.carrierEnt;
                friendlyCarrierPos = enemyFlag.pos;
            }

            /* Step B: Return dropped home flag (1 closest bot) */
            if (ownFlag.dropped) {
                const int32_t pick = PickClosestFree(bots, outAssignments, botCount, team, ownFlag.pos);
                if (pick >= 0) {
                    outAssignments[static_cast<size_t>(pick)].role = BotTeamRole::ReturnFlag;
                    outAssignments[static_cast<size_t>(pick)].targetPos = ownFlag.pos;
                    outAssignments[static_cast<size_t>(pick)].targetEnt = ownFlag.entnum;
                }
            }

            /* Step C: Intercept enemy carrier stealing our flag (up to 2 bots) */
            if (ownFlag.carried && ownFlag.carrierEnt > 0) {
                const int maxIntercept = (teamAlive >= 3) ? 2 : 1;
                for (int k = 0; k < maxIntercept; ++k) {
                    const int32_t pick = PickClosestFree(bots, outAssignments, botCount, team, ownFlag.pos);
                    if (pick < 0) break;
                    outAssignments[static_cast<size_t>(pick)].role = BotTeamRole::InterceptCarrier;
                    outAssignments[static_cast<size_t>(pick)].targetPos = ownFlag.pos;
                    outAssignments[static_cast<size_t>(pick)].targetEnt = ownFlag.carrierEnt;
                }
            }

            /* Step D: Escort friendly carrier (1 escort if team >= 3) */
            if (friendlyCarrierEnt > 0 && teamAlive >= 3) {
                const int32_t pick = PickClosestFree(bots, outAssignments, botCount, team, friendlyCarrierPos);
                if (pick >= 0) {
                    outAssignments[static_cast<size_t>(pick)].role = BotTeamRole::EscortCarrier;
                    outAssignments[static_cast<size_t>(pick)].targetPos = friendlyCarrierPos;
                    outAssignments[static_cast<size_t>(pick)].targetEnt = friendlyCarrierEnt;
                }
            }

            /* Step E: Defend home flag if at base (1 defender if team >= 2) */
            if (ownFlag.present && ownFlag.atBase && teamAlive >= 2) {
                const int32_t pick = PickClosestFree(bots, outAssignments, botCount, team, ownFlag.homePos);
                if (pick >= 0) {
                    outAssignments[static_cast<size_t>(pick)].role = BotTeamRole::DefendFlag;
                    outAssignments[static_cast<size_t>(pick)].targetPos = ownFlag.homePos;
                    outAssignments[static_cast<size_t>(pick)].targetEnt = ownFlag.entnum;
                }
            }

            /* Step F: Attack enemy flag (1..2 attackers; surplus bots stay Free to roam/control items!) */
            if (enemyFlag.present && !enemyFlag.carried) {
                const int maxAttack = (teamAlive >= 5) ? 2 : 1;
                for (int k = 0; k < maxAttack; ++k) {
                    const int32_t pick = PickClosestFree(bots, outAssignments, botCount, team, enemyFlag.pos);
                    if (pick < 0) break;
                    outAssignments[static_cast<size_t>(pick)].role = BotTeamRole::AttackFlag;
                    outAssignments[static_cast<size_t>(pick)].targetPos = enemyFlag.pos;
                    outAssignments[static_cast<size_t>(pick)].targetEnt = enemyFlag.entnum;
                }
            }
        }
        return;
    }

    /* 2. Freeze Tag: assign closest unfrozen teammate to rescue each frozen teammate */
    if (mode.freeze_tag) {
        for (int32_t idx : cache.players) {
            const bot_entity_snapshot_t &p = cache.all[static_cast<size_t>(idx)];
            if (p.is_spectator || (!p.is_frozen && p.pm_type != BOT_PM_FREEZE)) {
                continue;
            }
            const int32_t pick = PickClosestFree(bots, outAssignments, botCount, p.team, Vec3{p.origin});
            if (pick >= 0) {
                outAssignments[static_cast<size_t>(pick)].role = BotTeamRole::RescueFrozen;
                outAssignments[static_cast<size_t>(pick)].targetPos = Vec3{p.origin};
                outAssignments[static_cast<size_t>(pick)].targetEnt = p.entnum;
            }
        }
        return;
    }

    /* 3. Co-op / Horde: assign escort roles near human teammates while leaving others free */
    if (mode.coop || mode.horde) {
        int32_t humanEnt = -1;
        Vec3 humanPos{};
        for (int32_t idx : cache.players) {
            const bot_entity_snapshot_t &p = cache.all[static_cast<size_t>(idx)];
            if (!p.is_bot && !p.is_dead && !p.is_spectator) {
                humanEnt = p.entnum;
                humanPos = Vec3{p.origin};
                break;
            }
        }
        if (humanEnt > 0) {
            for (size_t i = 0; i < botCount; ++i) {
                if (!bots[i].alive) continue;
                if (Dist(bots[i].origin, humanPos) > 420.0f) {
                    outAssignments[i].role = mode.horde ? BotTeamRole::HordeDefend : BotTeamRole::CoopEscort;
                    outAssignments[i].targetPos = humanPos;
                    outAssignments[i].targetEnt = humanEnt;
                }
            }
        }
    }
}

} // namespace fntech2::bot::BotObjective
