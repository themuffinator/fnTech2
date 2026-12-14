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

#include "bot_handles.hpp"
#include "bot_math.hpp"
#include "bot_traits.hpp"
#include "bot_weapons.hpp"
#include "nav_types.hpp"
#include "server/bot_api.h"

#include <array>
#include <cstdint>
#include <vector>

namespace fntech2::bot {

inline constexpr size_t kMaxActiveBots = 64;
inline constexpr size_t kMaxTrackedEnemies = 16;
inline constexpr size_t kRecentNodesCount = 16;
inline constexpr size_t kMaxPortalReservations = 64;
inline constexpr size_t kMaxTimedItems = 96;

enum class MistakeKind : uint8_t {
    None = 0,
    LoseTrack,
    MistimedShot,
    WrongWeapon,
    LateDodge
};

enum class BotGoalType : uint8_t {
    None = 0,
    EmergencyEscape,
    ScriptedPoint,
    ScriptedFollow,
    DangerEvade,
    TeamObjective,
    CombatPosition,
    CombatRetreat,
    ItemControl,
    Roam
};

enum class BotTeamRole : uint8_t {
    Free = 0,
    CaptureFlag,
    ReturnFlag,
    InterceptCarrier,
    EscortCarrier,
    AttackFlag,
    DefendFlag,
    RescueFrozen,
    CoopEscort,
    HordeDefend
};

enum class ScriptedGoalMode : uint8_t {
    None = 0,
    MoveToPoint,
    FollowActor
};

struct EnemyMemorySlot {
    int32_t     entnum = -1;
    Vec3        lastSeenPos{};
    Vec3        lastSeenVel{};
    Vec3        visibleAimPoint{};
    float       lastSeenTime = -100.0f;
    float       lastLosCheckTime = -100.0f;
    float       firstDetectedTime = -100.0f;
    float       threatScore = 0.0f;
    float       lastHealth = 100.0f;
    bool        losVisible = false;
    bool        losFresh = false;
    bool        hasQuad = false;
    bool        isMonster = false;
    bool        onGround = true;
};

struct BotAgent {
    /* Slot identity */
    bool        active = false;
    int32_t     clientNum = -1;
    int32_t     entnum = -1;
    int32_t     preferredTeam = -1;
    char        name[32]{};
    char        skin[64]{};
    char        styleName[24]{};
    char        chatBank[24]{};
    float       baseSkillRequest = -1.0f;
    FastRng     rng{};

    /* Flat cache-hot POD traits resolved ONCE per spawn */
    BotTraits   traits{};

    /* Current frame self snapshot & deltas */
    bot_entity_snapshot_t self{};
    int32_t     prevHealth = 100;
    int32_t     prevFrags = 0;
    int32_t     deathCount = 0;
    float       spawnTime = 0.0f;
    float       deathTime = -100.0f;
    float       submergedSince = -100.0f;
    float       lastDamageTime = -100.0f;
    int32_t     lastAttackerEnt = -1;
    Vec3        lastDamageDir{};
    bool        wasDead = true;

    /* Perception memory */
    std::array<EnemyMemorySlot, kMaxTrackedEnemies> enemies{};
    uint32_t    enemyCount = 0;
    int32_t     currentEnemyEnt = -1;
    Vec3        heardOrigin{};
    float       heardTime = -100.0f;
    float       heardPriority = 0.0f;
    uint32_t    losRoundRobin = 0;

    /* Human aim physics state */
    Vec3        viewAngles{};
    Vec3        angVel{};
    Vec3        believedTargetPos{};
    Vec3        believedTargetVel{};
    int32_t     believedTargetEnt = -1;
    bool        hasTargetBelief = false;
    float       targetAcquireTime = -100.0f;
    float       reactionReadyTime = -100.0f;
    float       inFireConeTime = 0.0f;
    float       recoilPitch = 0.0f;
    float       recoilYaw = 0.0f;
    float       tremorPhase = 0.0f;
    float       watchSweepOffset = 0.0f;
    float       nextWatchSweepTime = 0.0f;
    bool        aimAnglesInitialized = false;

    /* Bounded under-pressure mistake state */
    MistakeKind activeMistake = MistakeKind::None;
    float       mistakeUntilTime = -100.0f;
    float       nextMistakeRollTime = 0.0f;
    WeaponKind  mistakeWeapon = WeaponKind::None;

    /* Combat & weapon state */
    WeaponKind  desiredWeapon = WeaponKind::Blaster;
    TriggerCadence desiredCadence = TriggerCadence::Hold;
    float       lastWeaponSwitchTime = -100.0f;
    float       lastFireTime = -100.0f;
    float       burstUntilTime = -100.0f;
    float       nextBurstTime = -100.0f;
    float       combatAdvantage = 0.0f;
    uint32_t    classicOwnedWeapons = (1u << 1); /* Blaster always owned */
    uint32_t    classicEmptyWeapons = 0u;
    WeaponKind  pendingSwitchWeapon = WeaponKind::None;
    float       pendingSwitchTime = -100.0f;
    float       nextThawUseTime = 0.0f;
    Vec3        dodgeDir{};
    float       dodgeUntilTime = -100.0f;
    float       dodgeDelayUntilTime = -100.0f;
    bool        dodgePending = false;
    Vec3        pendingDodgeDir{};

    /* Navigation & decoupled movement state */
    BotGoalType goalType = BotGoalType::None;
    BotTeamRole teamRole = BotTeamRole::Free;
    Vec3        goalPos{};
    int32_t     goalEnt = -1;
    int32_t     goalNode = -1;
    float       goalExpireTime = 0.0f;
    float       nextReplanTime = 0.0f;
    float       replanCooldownUntil = 0.0f;
    bool        needsPathSearch = false;

    NavPathResult path{};
    size_t      waypointIdx = 0;
    Vec3        smoothMoveWorld{};
    int         strafeDir = 1;
    float       nextStrafeFlipTime = 0.0f;
    int         strafeJumpSign = 1;
    float       jumpCooldownUntil = -100.0f;
    float       crouchHoldUntil = -100.0f;
    float       lastProgressTime = 0.0f;
    Vec3        lastProgressPos{};
    float       stuckTime = 0.0f;
    int         stuckRecoveryStep = 0;
    float       stuckLateralUntil = -100.0f;
    Vec3        stuckLateralDir{};
    bool        waitingForPlat = false;
    bool        ridingPlat = false;
    int32_t     reservedPortalIdx = -1;
    float       platWaitStartTime = 0.0f;
    bool        inAirUnexpected = false;
    float       airStartTime = 0.0f;

    /* Scripted game-API orders */
    ScriptedGoalMode scriptedMode = ScriptedGoalMode::None;
    Vec3        scriptedPoint{};
    float       scriptedTolerance = 32.0f;
    int32_t     scriptedActorEnt = -1;
    bool        scriptedStarted = false;

    /* Roam novelty memory & chat cooldown */
    std::array<int32_t, kRecentNodesCount> recentNodes{};
    uint32_t    recentNodeHead = 0;
    float       lastChatTime = -100.0f;
    float       nextRespawnTapTime = 0.0f;

    void ClearPerMapState() {
        enemyCount = 0;
        currentEnemyEnt = -1;
        heardTime = -100.0f;
        heardPriority = 0.0f;
        believedTargetEnt = -1;
        hasTargetBelief = false;
        aimAnglesInitialized = false;
        activeMistake = MistakeKind::None;
        mistakeUntilTime = -100.0f;
        goalType = BotGoalType::None;
        teamRole = BotTeamRole::Free;
        goalEnt = -1;
        goalNode = -1;
        goalExpireTime = 0.0f;
        nextReplanTime = 0.0f;
        replanCooldownUntil = 0.0f;
        needsPathSearch = false;
        path.Clear();
        waypointIdx = 0;
        smoothMoveWorld = {};
        stuckTime = 0.0f;
        stuckRecoveryStep = 0;
        waitingForPlat = false;
        ridingPlat = false;
        reservedPortalIdx = -1;
        inAirUnexpected = false;
        scriptedMode = ScriptedGoalMode::None;
        scriptedActorEnt = -1;
        scriptedStarted = false;
        recentNodes.fill(-1);
        recentNodeHead = 0;
        classicOwnedWeapons = (1u << 1);
        classicEmptyWeapons = 0u;
        pendingSwitchWeapon = WeaponKind::None;
        pendingSwitchTime = -100.0f;
        nextThawUseTime = 0.0f;
        wasDead = true;
    }

    void RememberNode(int32_t node) {
        if (node < 0) {
            return;
        }
        recentNodes[recentNodeHead % kRecentNodesCount] = node;
        ++recentNodeHead;
    }

    bool IsRecentNode(int32_t node) const {
        for (int32_t n : recentNodes) {
            if (n == node) {
                return true;
            }
        }
        return false;
    }
};

/*
 * Shared once-per-frame entity snapshot cache: avoids 32 bots calling
 * bridge.read_entity() redundantly across every active edict.
 * Pre-allocated vectors grow only up to map entity count on load -> 0 steady-state allocs.
 */
struct EntityFrameCache {
    std::vector<bot_entity_snapshot_t>  all;
    std::array<int32_t, BOT_MAX_EDICTS> indexByEntnum{};
    std::vector<int32_t>                players;     /* indices into all */
    std::vector<int32_t>                monsters;
    std::vector<int32_t>                items;
    std::vector<int32_t>                projectiles;
    std::vector<int32_t>                objectives;
    std::vector<int32_t>                hazards;

    void Init() {
        indexByEntnum.fill(-1);
        all.reserve(512);
        players.reserve(64);
        monsters.reserve(64);
        items.reserve(192);
        projectiles.reserve(64);
        objectives.reserve(16);
        hazards.reserve(32);
    }

    void Refresh(const bot_world_bridge_t &bridge, const EdictRegistry &registry, int32_t maxClients) {
        for (const auto &s : all) {
            if (s.entnum >= 0 && s.entnum < BOT_MAX_EDICTS) {
                indexByEntnum[static_cast<size_t>(s.entnum)] = -1;
            }
        }
        all.clear();
        players.clear();
        monsters.clear();
        items.clear();
        projectiles.clear();
        objectives.clear();
        hazards.clear();

        if (!bridge.read_entity || !bridge.get_num_edicts) {
            return;
        }

        const int32_t numEdicts = std::min(bridge.get_num_edicts(bridge.user_data), BOT_MAX_EDICTS);
        auto addEnt = [&](int32_t entnum) {
            if (entnum < 1 || entnum >= numEdicts) {
                return;
            }
            if (indexByEntnum[static_cast<size_t>(entnum)] >= 0) {
                return;
            }
            bot_entity_snapshot_t snap{};
            if (!bridge.read_entity(bridge.user_data, entnum, &snap) || !snap.inuse) {
                return;
            }
            const int32_t idx = static_cast<int32_t>(all.size());
            all.push_back(snap);
            indexByEntnum[static_cast<size_t>(entnum)] = idx;

            const uint32_t cat = snap.categories;
            if (cat & BOT_ENTCAT_PLAYER) {
                players.push_back(idx);
            }
            if (cat & BOT_ENTCAT_MONSTER) {
                monsters.push_back(idx);
            }
            if (cat & BOT_ENTCAT_ITEM) {
                items.push_back(idx);
            }
            if (cat & (BOT_ENTCAT_PROJECTILE | BOT_ENTCAT_EXPLOSIVE)) {
                projectiles.push_back(idx);
            }
            if (cat & BOT_ENTCAT_OBJECTIVE) {
                objectives.push_back(idx);
            }
            if (cat & BOT_ENTCAT_HAZARD) {
                hazards.push_back(idx);
            }
        };

        /* Always read player slots 1..maxClients first */
        const int32_t mc = std::min(maxClients, numEdicts - 1);
        for (int32_t e = 1; e <= mc; ++e) {
            addEnt(e);
        }

        /* If edicts were registered (q2re), scan them; also scan remaining active edicts
         * (classic Q2 doesn't call RegisterEdict, and projectiles aren't always registered). */
        const uint16_t *regData = registry.Data();
        const uint32_t regCount = registry.Count();
        for (uint32_t i = 0; i < regCount; ++i) {
            addEnt(static_cast<int32_t>(regData[i]));
        }
        for (int32_t e = mc + 1; e < numEdicts; ++e) {
            addEnt(e);
        }
    }

    const bot_entity_snapshot_t *Find(int32_t entnum) const {
        if (entnum < 0 || entnum >= BOT_MAX_EDICTS) {
            return nullptr;
        }
        const int32_t idx = indexByEntnum[static_cast<size_t>(entnum)];
        return (idx >= 0 && static_cast<size_t>(idx) < all.size())
                   ? &all[static_cast<size_t>(idx)]
                   : nullptr;
    }
};

/* Traffic reservation table for lifts (func_plat) & jump pads (trigger_push) */
struct PortalReservation {
    int32_t portalIdx = -1;
    int32_t botClient = -1;
    float   expireTime = 0.0f;
};

struct PortalReservationTable {
    std::array<PortalReservation, kMaxPortalReservations> slots{};

    void Clear() {
        for (auto &s : slots) {
            s = {};
        }
    }

    bool TryReserve(int32_t portalIdx, int32_t botClient, float now, float duration) {
        int freeSlot = -1;
        for (size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].expireTime <= now) {
                slots[i].portalIdx = -1;
                slots[i].botClient = -1;
                if (freeSlot < 0) {
                    freeSlot = static_cast<int>(i);
                }
                continue;
            }
            if (slots[i].portalIdx == portalIdx) {
                if (slots[i].botClient == botClient) {
                    slots[i].expireTime = now + duration;
                    return true;
                }
                return false; /* reserved by another bot */
            }
        }
        if (freeSlot >= 0) {
            slots[static_cast<size_t>(freeSlot)] = {portalIdx, botClient, now + duration};
            return true;
        }
        return true;
    }

    void Release(int32_t portalIdx, int32_t botClient) {
        for (auto &s : slots) {
            if (s.portalIdx == portalIdx && s.botClient == botClient) {
                s = {};
            }
        }
    }

    bool IsReservedByOther(int32_t portalIdx, int32_t botClient, float now) const {
        for (const auto &s : slots) {
            if (s.portalIdx == portalIdx && s.expireTime > now && s.botClient != botClient) {
                return true;
            }
        }
        return false;
    }
};

/* Witnessed major-item respawn tracker (Quad, Megahealth, Armor, Power Weapons) */
struct TimedItemRecord {
    int32_t entnum = -1;
    Vec3    origin{};
    float   estimatedRespawnTime = 0.0f;
    float   baseImportance = 1.0f;
    bool    wasAvailable = true;
};

struct ItemRespawnTracker {
    std::array<TimedItemRecord, kMaxTimedItems> records{};
    std::array<int32_t, BOT_MAX_EDICTS> cachedNodeByEnt{};
    uint32_t count = 0;

    void Clear() {
        count = 0;
        cachedNodeByEnt.fill(-2); /* -2 = uncached, -1 = no node, >=0 = nav node */
    }

    static float DefaultRespawnDelay(const bot_entity_snapshot_t &snap, bool weaponsStay) {
        if (snap.categories & BOT_ENTCAT_POWERUP) {
            if (snap.categories & BOT_ENTCAT_HEALTH) {
                return 30.0f; /* Megahealth */
            }
            return 60.0f;
        }
        if (snap.categories & BOT_ENTCAT_ARMOR) {
            return 20.0f;
        }
        if (snap.categories & BOT_ENTCAT_WEAPON) {
            return weaponsStay ? 0.0f : 30.0f;
        }
        return 30.0f;
    }

    void UpdateFromSnapshot(const EntityFrameCache &cache, float now, bool weaponsStay = false) {
        for (int32_t idx : cache.items) {
            const bot_entity_snapshot_t &item = cache.all[static_cast<size_t>(idx)];
            const bool isMajor = (item.categories & (BOT_ENTCAT_POWERUP | BOT_ENTCAT_ARMOR | BOT_ENTCAT_WEAPON)) != 0;
            if (!isMajor) {
                continue;
            }
            const bool available = !item.is_hidden && item.modelindex > 0 && item.solid != 0;
            const float gameRespawn = (item.respawntime > 0)
                                          ? static_cast<float>(item.respawntime) * 0.001f
                                          : 0.0f;

            TimedItemRecord *rec = nullptr;
            for (uint32_t i = 0; i < count; ++i) {
                if (records[i].entnum == item.entnum) {
                    rec = &records[i];
                    break;
                }
            }
            if (!rec) {
                if (count >= kMaxTimedItems) {
                    continue;
                }
                rec = &records[count++];
                rec->entnum = item.entnum;
                rec->origin = Vec3{item.origin};
                rec->wasAvailable = available;
                rec->estimatedRespawnTime = available
                                                ? 0.0f
                                                : ((gameRespawn > now) ? gameRespawn
                                                                       : (now + DefaultRespawnDelay(item, weaponsStay)));
                rec->baseImportance = (item.categories & BOT_ENTCAT_POWERUP) ? 3.5f
                                    : (item.categories & BOT_ENTCAT_ARMOR)   ? 2.2f
                                                                              : 1.6f;
            } else {
                if (rec->wasAvailable && !available) {
                    /* Item was just picked up -> start respawn timer */
                    rec->estimatedRespawnTime = (gameRespawn > now)
                                                    ? gameRespawn
                                                    : (now + DefaultRespawnDelay(item, weaponsStay));
                } else if (!available && gameRespawn > now) {
                    rec->estimatedRespawnTime = gameRespawn;
                } else if (available) {
                    rec->estimatedRespawnTime = 0.0f;
                }
                rec->wasAvailable = available;
            }
        }
    }

    float SecondsUntilRespawn(int32_t entnum, float now) const {
        for (uint32_t i = 0; i < count; ++i) {
            if (records[i].entnum == entnum) {
                if (records[i].wasAvailable) {
                    return 0.0f;
                }
                return std::max(0.0f, records[i].estimatedRespawnTime - now);
            }
        }
        return -1.0f;
    }
};

inline bool IsHostile(const bot_entity_snapshot_t &self,
                      const bot_entity_snapshot_t &other,
                      const bot_gamemode_info_t &mode) {
    if (other.entnum == self.entnum || !other.inuse || other.is_dead || other.is_spectator) {
        return false;
    }
    if (other.categories & BOT_ENTCAT_MONSTER) {
        return other.takes_damage && other.health > 0;
    }
    if (!(other.categories & BOT_ENTCAT_PLAYER)) {
        return false;
    }
    if (mode.coop || mode.horde) {
        return false;
    }
    if (mode.freeze_tag && (other.is_frozen || other.pm_type == BOT_PM_FREEZE)) {
        return false;
    }
    if ((mode.teamplay || mode.ctf || mode.freeze_tag) &&
        self.team != 0 && other.team != 0 && self.team == other.team) {
        return false;
    }
    return true;
}

inline bool IsTeammate(const bot_entity_snapshot_t &self,
                       const bot_entity_snapshot_t &other,
                       const bot_gamemode_info_t &mode) {
    if (other.entnum == self.entnum || !other.inuse || other.is_spectator) {
        return false;
    }
    if (!(other.categories & BOT_ENTCAT_PLAYER)) {
        return false;
    }
    if (mode.coop || mode.horde) {
        return true;
    }
    if ((mode.teamplay || mode.ctf || mode.freeze_tag) &&
        self.team != 0 && other.team != 0 && self.team == other.team) {
        return true;
    }
    return false;
}

} // namespace fntech2::bot
