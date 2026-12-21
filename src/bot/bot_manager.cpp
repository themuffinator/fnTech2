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

#include "bot_manager.hpp"
#include "bot_profiler.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fntech2::bot {

namespace {

/* EF_FLAG1 = BIT(18), EF_FLAG2 = BIT(19) from inc/shared/shared.h */
constexpr uint64_t kEfFlag1 = (1ULL << 18);
constexpr uint64_t kEfFlag2 = (1ULL << 19);

const char *TeamRoleName(BotTeamRole r) {
    switch (r) {
    case BotTeamRole::CaptureFlag:      return "cap";
    case BotTeamRole::ReturnFlag:       return "return";
    case BotTeamRole::InterceptCarrier: return "intercept";
    case BotTeamRole::EscortCarrier:    return "escort";
    case BotTeamRole::AttackFlag:       return "attack";
    case BotTeamRole::DefendFlag:       return "defend";
    case BotTeamRole::RescueFrozen:     return "thaw";
    case BotTeamRole::CoopEscort:       return "coop";
    case BotTeamRole::HordeDefend:      return "horde";
    default:                            return "free";
    }
}

bool ContainsI(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    const size_t nlen = std::strlen(needle);
    for (const char *p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               std::tolower(static_cast<unsigned char>(p[i])) ==
                   std::tolower(static_cast<unsigned char>(needle[i]))) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

void UpdateClassicWeaponMemory(BotAgent &bot, const WeaponCatalog &weapons, float now, bool infiniteAmmo) {
    const WeaponKind cur = weapons.FromWeaponItemId(bot.self.weapon);
    const size_t curIdx = static_cast<size_t>(cur);
    if (cur != WeaponKind::None && curIdx < 32) {
        bot.classicOwnedWeapons |= (1u << curIdx);
        const WeaponSpec &spec = weapons.Spec(cur);
        if (spec.ammoPerShot <= 0 || infiniteAmmo || bot.self.ammo_current >= spec.ammoPerShot) {
            bot.classicEmptyWeapons &= ~(1u << curIdx);
        } else {
            bot.classicEmptyWeapons |= (1u << curIdx);
        }
        if (bot.pendingSwitchWeapon == cur) {
            bot.pendingSwitchWeapon = WeaponKind::None;
        }
    }

    /* If a classic `use <weapon>` command failed to switch after 0.60s, mark weapon empty until ammo pickup */
    if (bot.pendingSwitchWeapon != WeaponKind::None && (now - bot.pendingSwitchTime) > 0.60f) {
        const size_t pi = static_cast<size_t>(bot.pendingSwitchWeapon);
        if (pi > 1 && pi < 32 && bot.pendingSwitchWeapon != cur) {
            bot.classicEmptyWeapons |= (1u << pi);
        }
        bot.pendingSwitchWeapon = WeaponKind::None;
    }

    /* Learn picked-up weapons and ammo refills from classic STAT_PICKUP_STRING */
    const char *pickup = bot.self.pickup_item_name;
    if (pickup && pickup[0]) {
        auto grantW = [&](WeaponKind wk) {
            const size_t wi = static_cast<size_t>(wk);
            bot.classicOwnedWeapons |= (1u << wi);
            bot.classicEmptyWeapons &= ~(1u << wi);
        };
        auto refillW = [&](WeaponKind wk) {
            bot.classicEmptyWeapons &= ~(1u << static_cast<size_t>(wk));
        };

        if (ContainsI(pickup, "Super Shotgun"))        grantW(WeaponKind::SuperShotgun);
        else if (ContainsI(pickup, "Shotgun"))         grantW(WeaponKind::Shotgun);
        else if (ContainsI(pickup, "Machinegun"))      grantW(WeaponKind::Machinegun);
        else if (ContainsI(pickup, "Chaingun"))        grantW(WeaponKind::Chaingun);
        else if (ContainsI(pickup, "Grenade Launcher"))grantW(WeaponKind::GrenadeLauncher);
        else if (ContainsI(pickup, "Rocket Launcher")) grantW(WeaponKind::RocketLauncher);
        else if (ContainsI(pickup, "HyperBlaster"))    grantW(WeaponKind::HyperBlaster);
        else if (ContainsI(pickup, "Railgun"))         grantW(WeaponKind::Railgun);
        else if (ContainsI(pickup, "BFG"))             grantW(WeaponKind::Bfg10k);
        else if (ContainsI(pickup, "Chainfist"))       grantW(WeaponKind::Chainfist);
        else if (ContainsI(pickup, "Ionripper"))       grantW(WeaponKind::IonRipper);
        else if (ContainsI(pickup, "Phalanx"))         grantW(WeaponKind::Phalanx);
        else if (ContainsI(pickup, "ETF"))             grantW(WeaponKind::EtfRifle);
        else if (ContainsI(pickup, "Prox"))            grantW(WeaponKind::ProxLauncher);
        else if (ContainsI(pickup, "Plasma Beam"))     grantW(WeaponKind::PlasmaBeam);
        else if (ContainsI(pickup, "Disruptor"))       grantW(WeaponKind::Disruptor);
        else if (ContainsI(pickup, "Shells"))          { refillW(WeaponKind::Shotgun); refillW(WeaponKind::SuperShotgun); }
        else if (ContainsI(pickup, "Bullets"))         { refillW(WeaponKind::Machinegun); refillW(WeaponKind::Chaingun); }
        else if (ContainsI(pickup, "Rockets"))         { refillW(WeaponKind::RocketLauncher); }
        else if (ContainsI(pickup, "Slugs"))           { refillW(WeaponKind::Railgun); }
        else if (ContainsI(pickup, "Cells"))           { refillW(WeaponKind::HyperBlaster); refillW(WeaponKind::Bfg10k); refillW(WeaponKind::IonRipper); refillW(WeaponKind::PlasmaBeam); }
        else if (ContainsI(pickup, "Grenades"))        { refillW(WeaponKind::GrenadeLauncher); refillW(WeaponKind::HandGrenade); }
        else if (ContainsI(pickup, "Mag Slug"))        { refillW(WeaponKind::Phalanx); }
        else if (ContainsI(pickup, "Flechette"))       { refillW(WeaponKind::EtfRifle); }
        else if (ContainsI(pickup, "Rounds"))          { refillW(WeaponKind::Disruptor); }
    }

    bot.classicOwnedWeapons |= (1u << static_cast<size_t>(WeaponKind::Blaster));
    bot.self.classic_weapon_mask = bot.classicOwnedWeapons & ~bot.classicEmptyWeapons;
}

bool EqIgnoreCase(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (std::tolower(static_cast<unsigned char>(*a)) !=
            std::tolower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

const char *GoalTypeName(BotGoalType t) {
    switch (t) {
    case BotGoalType::EmergencyEscape: return "escape";
    case BotGoalType::ScriptedPoint:   return "order_pt";
    case BotGoalType::ScriptedFollow:  return "follow";
    case BotGoalType::DangerEvade:     return "evade";
    case BotGoalType::TeamObjective:   return "objective";
    case BotGoalType::CombatPosition:  return "combat";
    case BotGoalType::CombatRetreat:   return "retreat";
    case BotGoalType::ItemControl:     return "item";
    case BotGoalType::Roam:            return "roam";
    default:                           return "idle";
    }
}

Vec3 EyePosOf(const bot_entity_snapshot_t &snap) {
    const float vh = (snap.viewheight != 0)
                         ? static_cast<float>(snap.viewheight)
                         : (snap.is_crouching ? kEyeHeightCrouch : kEyeHeightStand);
    return Vec3{snap.origin[0], snap.origin[1], snap.origin[2] + vh};
}

} // namespace

BotManager::BotManager() {
    entityCache_.Init();
    itemTracker_.Clear();
    for (auto &b : bots_) {
        b.path.waypoints.reserve(64);
    }
    assignIdxBySlot_.fill(-1);
}

BotAgent *BotManager::FindBotByClient(int32_t clientNum) {
    if (clientNum < 0) return nullptr;
    for (auto &b : bots_) {
        if (b.active && b.clientNum == clientNum) {
            return &b;
        }
    }
    return nullptr;
}

BotAgent *BotManager::FindBotByEnt(int32_t entnum) {
    if (entnum <= 0) return nullptr;
    for (auto &b : bots_) {
        if (b.active && b.entnum == entnum) {
            return &b;
        }
    }
    return nullptr;
}

const BotAgent *BotManager::FindBotByEnt(int32_t entnum) const {
    if (entnum <= 0) return nullptr;
    for (const auto &b : bots_) {
        if (b.active && b.entnum == entnum) {
            return &b;
        }
    }
    return nullptr;
}

void BotManager::OnMapUnload() {
    visCache_.Clear();
    soundRing_.Clear();
    reservations_.Clear();
    itemTracker_.Clear();
    chat_.ResetMapState();
    redFlag_ = {};
    blueFlag_ = {};
    simTime_ = 0.0f;
    nextMinClientCheck_ = 1.0f;

    /* Preserve persistent bot slots across gamemap transitions, wiping only per-map nav/memory */
    for (auto &b : bots_) {
        if (b.active) {
            b.ClearPerMapState();
        }
    }
}

void BotManager::EnsureFsAssetsLoaded(const bot_world_bridge_t &bridge) {
    if (!fsAssetsLoaded_) {
        traitsDb_.LoadOptionalFromFs(bridge, weapons_);
        chat_.LoadOptionalFromFs(bridge);
        fsAssetsLoaded_ = true;
    }
}

void BotManager::OnMapLoad(const bot_world_bridge_t &bridge, const bot_config_t &cfg) {
    bot_gamemode_info_t mode{};
    if (bridge.get_gamemode) {
        bridge.get_gamemode(bridge.user_data, &mode);
    }
    weapons_.Bind(bridge, mode.is_rerelease);

    /* Defer optional bot VFS JSON/chat probing until at least one bot is active
     * or auto-fill (bot_minClients) is configured, avoiding wasted I/O in SP. */
    if (activeCount_ > 0 || cfg.min_clients > 0) {
        EnsureFsAssetsLoaded(bridge);
    }

    visCache_.Clear();
    soundRing_.Clear();
    reservations_.Clear();
    itemTracker_.Clear();
    chat_.ResetMapState();
    redFlag_ = {};
    blueFlag_ = {};
    simTime_ = static_cast<float>(mode.server_time_ms) * 0.001f;
    nextMinClientCheck_ = simTime_ + 1.0f;

    /* Queue an atmospheric level-start callout on at most one persistent bot */
    for (auto &b : bots_) {
        if (b.active) {
            b.ClearPerMapState();
            if (chat_.QueueEvent(b, ChatEvent::LevelStart, false, simTime_,
                                 cfg.chat_delay_scale, cfg.chat_enable)) {
                break;
            }
        }
    }
}

void BotManager::OnClientDisconnect(int32_t clientNum) {
    BotAgent *bot = FindBotByClient(clientNum);
    if (!bot) {
        return;
    }
    if (bot->reservedPortalIdx >= 0) {
        reservations_.Release(bot->reservedPortalIdx, bot->clientNum);
    }
    bot->active = false;
    bot->clientNum = -1;
    bot->entnum = -1;
    bot->ClearPerMapState();
    if (activeCount_ > 0) {
        --activeCount_;
    }
}

void BotManager::OnSound(const bot_sound_event_t &ev, float now) {
    soundRing_.Push(ev, now);
}

void BotManager::OnChatHeard(int32_t senderClient, bool teamOnly, const char *text,
                             float now, const bot_config_t &cfg) {
    /* Ignore bot's own chat to prevent feedback loops */
    if (FindBotByClient(senderClient) != nullptr) {
        return;
    }
    chat_.OnHumanChatHeard(bots_.data(), bots_.size(), senderClient, teamOnly, text,
                           now, cfg.chat_delay_scale, cfg.chat_enable);
}

bot_goal_return_t BotManager::MoveToPoint(int32_t botEntnum, const Vec3 &point, float moveTolerance) {
    BotAgent *bot = FindBotByEnt(botEntnum);
    if (!bot || bot->self.is_dead) {
        return BOT_GOAL_ERROR;
    }
    const float tol = std::max(16.0f, moveTolerance);
    if (Dist(Vec3{bot->self.origin}, point) <= tol) {
        bot->scriptedMode = ScriptedGoalMode::None;
        bot->scriptedStarted = false;
        return BOT_GOAL_FINISHED;
    }
    const bool fresh = (bot->scriptedMode != ScriptedGoalMode::MoveToPoint) ||
                       Dist(bot->scriptedPoint, point) > 12.0f;
    bot->scriptedMode = ScriptedGoalMode::MoveToPoint;
    bot->scriptedPoint = point;
    bot->scriptedTolerance = tol;
    bot->scriptedActorEnt = -1;
    if (fresh) {
        bot->scriptedStarted = true;
        bot->nextReplanTime = 0.0f;
        return BOT_GOAL_STARTED;
    }
    return BOT_GOAL_IN_PROGRESS;
}

bot_goal_return_t BotManager::FollowActor(int32_t botEntnum, int32_t actorEntnum) {
    BotAgent *bot = FindBotByEnt(botEntnum);
    if (!bot || bot->self.is_dead || actorEntnum <= 0 || actorEntnum == botEntnum) {
        return BOT_GOAL_ERROR;
    }
    const bot_entity_snapshot_t *actor = entityCache_.Find(actorEntnum);
    if (actor && actor->is_dead) {
        bot->scriptedMode = ScriptedGoalMode::None;
        bot->scriptedStarted = false;
        return BOT_GOAL_FINISHED;
    }
    const bool fresh = (bot->scriptedMode != ScriptedGoalMode::FollowActor) ||
                       (bot->scriptedActorEnt != actorEntnum);
    bot->scriptedMode = ScriptedGoalMode::FollowActor;
    bot->scriptedActorEnt = actorEntnum;
    if (fresh) {
        bot->scriptedStarted = true;
        bot->nextReplanTime = 0.0f;
        return BOT_GOAL_STARTED;
    }
    return BOT_GOAL_IN_PROGRESS;
}

int32_t BotManager::AddBot(const bot_world_bridge_t &bridge,
                           const bot_config_t &cfg,
                           NavSystem &nav,
                           bot_nav_stats_t &stats,
                           const char *nameOrChar,
                           float skillOverride,
                           int32_t teamOverride,
                           const char *styleOverride) {
    if (!bridge.alloc_bot_slot || activeCount_ >= kMaxActiveBots) {
        return -1;
    }

    EnsureFsAssetsLoaded(bridge);

    /* Find a free internal BotAgent slot */
    BotAgent *slot = nullptr;
    for (auto &b : bots_) {
        if (!b.active) {
            slot = &b;
            break;
        }
    }
    if (!slot) {
        return -1;
    }

    /* Ensure player navmesh is built/loaded lazily on first bot join */
    if (!nav.IsReady(NavHull::Player)) {
        nav.EnsureReady(NavHull::Player, false, bridge, stats);
    }

    FastRng pickRng(0xA341316Cu ^ (spawnSeedCounter_++ * 2654435761u));

    /* Resolve character from built-in / filesystem roster */
    const BotCharacterDef *charDef = nullptr;
    std::string chosenName;
    std::string chosenSkin = "male/grunt";
    std::string chosenStyle = "skirmisher";
    std::string chosenChat = "tactical";

    if (nameOrChar && nameOrChar[0]) {
        charDef = traitsDb_.FindCharacter(nameOrChar);
        if (charDef) {
            chosenName = charDef->name;
            chosenSkin = charDef->skin;
            chosenStyle = charDef->styleName;
            chosenChat = charDef->chatBank;
        } else {
            /* Custom name: pick random character template for skin/voice, override display name */
            std::vector<std::string> used;
            for (const auto &b : bots_) {
                if (b.active) used.emplace_back(b.name);
            }
            charDef = &traitsDb_.PickNextCharacter(used, pickRng);
            chosenName = nameOrChar;
            chosenSkin = charDef->skin;
            chosenStyle = charDef->styleName;
            chosenChat = charDef->chatBank;
        }
    } else {
        std::vector<std::string> used;
        for (const auto &b : bots_) {
            if (b.active) used.emplace_back(b.name);
        }
        charDef = &traitsDb_.PickNextCharacter(used, pickRng);
        chosenName = charDef->name;
        chosenSkin = charDef->skin;
        chosenStyle = charDef->styleName;
        chosenChat = charDef->chatBank;
    }

    if (styleOverride && styleOverride[0]) {
        chosenStyle = styleOverride;
    }

    /* Auto-balance team if CTF/teamplay and teamOverride < 0 */
    bot_gamemode_info_t mode{};
    if (bridge.get_gamemode) {
        bridge.get_gamemode(bridge.user_data, &mode);
    }
    int32_t prefTeam = teamOverride;
    if (prefTeam < 0 && (mode.ctf || mode.teamplay || mode.freeze_tag)) {
        int red = 0, blue = 0;
        for (const auto &b : bots_) {
            if (!b.active) continue;
            const int t = b.self.team > 0 ? b.self.team : b.preferredTeam;
            if (t == 1) ++red;
            else if (t == 2) ++blue;
        }
        prefTeam = (red <= blue) ? 1 : 2;
    }

    const int32_t clientNum = bridge.alloc_bot_slot(bridge.user_data,
                                                    chosenName.c_str(),
                                                    chosenSkin.c_str(),
                                                    "",
                                                    prefTeam);
    if (clientNum < 0) {
        return -1;
    }

    /* Populate cache-hot BotAgent & resolve flat POD BotTraits ONCE at spawn */
    slot->ClearPerMapState();
    slot->active = true;
    slot->clientNum = clientNum;
    slot->entnum = clientNum + 1;
    slot->preferredTeam = prefTeam;
    slot->baseSkillRequest = skillOverride;
    slot->rng = pickRng;
    std::snprintf(slot->name, sizeof(slot->name), "%s", chosenName.c_str());
    std::snprintf(slot->skin, sizeof(slot->skin), "%s", chosenSkin.c_str());
    std::snprintf(slot->styleName, sizeof(slot->styleName), "%s", chosenStyle.c_str());
    std::snprintf(slot->chatBank, sizeof(slot->chatBank), "%s", chosenChat.c_str());

    const float baseSkill = (skillOverride >= 1.0f && skillOverride <= 5.0f) ? skillOverride : cfg.skill;
    slot->traits = traitsDb_.ResolveTraits(baseSkill, cfg.skill_variance, charDef,
                                           styleOverride, slot->rng);
    slot->spawnTime = simTime_;
    slot->prevHealth = 100;
    slot->prevFrags = 0;
    slot->deathCount = 0;
    slot->wasDead = true;

    ++activeCount_;

    chat_.QueueEvent(*slot, ChatEvent::EnterGame, false, simTime_,
                     cfg.chat_delay_scale, cfg.chat_enable);
    return clientNum;
}

bool BotManager::RemoveBot(const bot_world_bridge_t &bridge, const char *nameOrSlot) {
    if (activeCount_ == 0) {
        return false;
    }
    BotAgent *victim = nullptr;
    if (!nameOrSlot || !nameOrSlot[0]) {
        /* Remove last active bot */
        for (size_t i = bots_.size(); i > 0; --i) {
            if (bots_[i - 1].active) {
                victim = &bots_[i - 1];
                break;
            }
        }
    } else {
        /* Try matching by name first */
        for (auto &b : bots_) {
            if (b.active && EqIgnoreCase(b.name, nameOrSlot)) {
                victim = &b;
                break;
            }
        }
        /* Try numeric client slot */
        if (!victim && std::isdigit(static_cast<unsigned char>(nameOrSlot[0]))) {
            const int32_t slotNum = std::atoi(nameOrSlot);
            victim = FindBotByClient(slotNum);
        }
    }

    if (!victim) {
        return false;
    }

    const int32_t cnum = victim->clientNum;
    if (bridge.free_bot_slot) {
        bridge.free_bot_slot(bridge.user_data, cnum, "removed");
    }
    /* Ensure cleanup even if bridge didn't fire OnClientDisconnect callback */
    OnClientDisconnect(cnum);
    return true;
}

int32_t BotManager::KickAllBots(const bot_world_bridge_t &bridge) {
    int32_t removed = 0;
    for (auto &b : bots_) {
        if (!b.active) continue;
        const int32_t cnum = b.clientNum;
        if (bridge.free_bot_slot) {
            bridge.free_bot_slot(bridge.user_data, cnum, "kicked");
        }
        OnClientDisconnect(cnum);
        ++removed;
    }
    return removed;
}

void BotManager::MaintainMinClients(const bot_world_bridge_t &bridge,
                                    const bot_config_t &cfg,
                                    const bot_gamemode_info_t &mode,
                                    NavSystem &nav,
                                    bot_nav_stats_t &stats) {
    if (cfg.min_clients <= 0 || simTime_ < nextMinClientCheck_) {
        return;
    }
    nextMinClientCheck_ = simTime_ + 0.5f;

    const int32_t targetClients = std::min(cfg.min_clients, mode.maxclients);
    const int32_t totalClients = mode.human_clients + static_cast<int32_t>(activeCount_);

    if (totalClients < targetClients) {
        AddBot(bridge, cfg, nav, stats, "", -1.0f, -1, "");
    } else if (totalClients > targetClients && activeCount_ > 0) {
        RemoveBot(bridge, "");
    }
}

void BotManager::PreFrame(const bot_world_bridge_t &bridge,
                          const bot_config_t &cfg,
                          const EdictRegistry &registry,
                          NavSystem &nav,
                          bot_nav_stats_t &stats) {
    bot_gamemode_info_t mode{};
    if (bridge.get_gamemode) {
        bridge.get_gamemode(bridge.user_data, &mode);
    }

    const float dt = (mode.frame_time_ms > 0)
                         ? Clamp(static_cast<float>(mode.frame_time_ms) * 0.001f, 0.005f, 0.10f)
                         : 0.025f;
    simTime_ = (mode.server_time_ms > 0)
                   ? (static_cast<float>(mode.server_time_ms) * 0.001f)
                   : (simTime_ + dt);

    MaintainMinClients(bridge, cfg, mode, nav, stats);

    if (activeCount_ == 0) {
        return;
    }

    /* Ensure navigation is ready whenever at least 1 bot is active */
    if (!nav.IsReady(NavHull::Player)) {
        nav.EnsureReady(NavHull::Player, false, bridge, stats);
    }

    /* 1. Refresh shared entity snapshot cache ONCE for all bots */
    entityCache_.Refresh(bridge, registry, mode.maxclients);
    itemTracker_.UpdateFromSnapshot(entityCache_, simTime_, (mode.dmflags & BOT_DMFLAG_WEAPONS_STAY) != 0);

    /* 2. Refresh each bot's self snapshot & build deterministic team-role descriptors */
    size_t descCount = 0;
    assignIdxBySlot_.fill(-1);

    for (size_t s = 0; s < bots_.size(); ++s) {
        BotAgent &b = bots_[s];
        if (!b.active) {
            continue;
        }
        const bot_entity_snapshot_t *selfSnap = entityCache_.Find(b.entnum);
        if (selfSnap) {
            b.self = *selfSnap;
        } else if (bridge.read_entity) {
            bridge.read_entity(bridge.user_data, b.entnum, &b.self);
        }

        /* Detect kill & death chat triggers and respawn trait re-roll */
        if (b.self.frags > b.prevFrags && !b.wasDead) {
            chat_.QueueEvent(b, ChatEvent::Kill, false, simTime_, cfg.chat_delay_scale, cfg.chat_enable);
        }
        if (b.self.is_dead && !b.wasDead) {
            ++b.deathCount;
            b.deathTime = simTime_;
            b.nextRespawnTapTime = simTime_ + b.rng.Range(0.45f, 1.15f);
            b.currentEnemyEnt = -1;
            b.path.Clear();
            b.waypointIdx = 0;
            b.waitingForPlat = false;
            b.ridingPlat = false;
            if (b.reservedPortalIdx >= 0) {
                reservations_.Release(b.reservedPortalIdx, b.clientNum);
                b.reservedPortalIdx = -1;
            }
            chat_.QueueEvent(b, ChatEvent::Death, false, simTime_, cfg.chat_delay_scale, cfg.chat_enable);
        } else if (!b.self.is_dead && b.wasDead) {
            /* Fresh spawn: reset progress timers & re-sync view angles */
            b.spawnTime = simTime_;
            b.lastProgressPos = Vec3{b.self.origin};
            b.lastProgressTime = simTime_;
            b.aimAnglesInitialized = false;
            b.watchTargetValid = false;
            b.stuckTime = 0.0f;
            b.stuckRecoveryStep = 0;
            b.waitingForPlat = false;
            b.ridingPlat = false;
            b.inAirUnexpected = false;
            b.submergedSince = simTime_;
            b.classicOwnedWeapons = (1u << static_cast<size_t>(WeaponKind::Blaster));
            b.classicEmptyWeapons = 0u;
            b.pendingSwitchWeapon = WeaponKind::None;
        }

        if (!mode.is_rerelease && !b.self.is_dead && !b.self.is_spectator) {
            UpdateClassicWeaponMemory(b, weapons_, simTime_, (mode.dmflags & BOT_DMFLAG_INFINITE_AMMO) != 0);
        }

        if (b.self.waterlevel >= 3) {
            if (b.submergedSince < b.spawnTime) {
                b.submergedSince = simTime_;
            }
        } else {
            b.submergedSince = simTime_;
        }

        const size_t di = descCount++;
        BotObjective::TeamBotDesc &d = teamDescs_[di];
        d.botSlot = static_cast<int32_t>(s);
        d.entnum = b.entnum;

        /* If map switched from FFA to CTF/Teamplay, balance unassigned bots into red/blue */
        if ((mode.ctf || mode.teamplay || mode.freeze_tag) && b.self.team == 0) {
            if (b.preferredTeam != 1 && b.preferredTeam != 2) {
                b.preferredTeam = ((di & 1u) == 0u) ? 1 : 2;
            }
            if (bridge.emit_client_cmd && (mode.server_frame % 10u) == (static_cast<uint32_t>(s) % 10u)) {
                bridge.emit_client_cmd(bridge.user_data, b.clientNum,
                                       b.preferredTeam == 1 ? "team red" : "team blue");
            }
        }

        d.team = b.self.team > 0 ? b.self.team : b.preferredTeam;
        d.origin = Vec3{b.self.origin};
        d.alive = !b.self.is_dead && !b.self.is_spectator && !b.self.is_frozen;
        d.carryingFlag = (b.self.effects & (kEfFlag1 | kEfFlag2)) != 0;
        d.frozen = b.self.is_frozen || (b.self.pm_type == BOT_PM_FREEZE);
        d.objectiveFocus = b.traits.objectiveFocus;
        assignIdxBySlot_[s] = static_cast<int32_t>(di);
    }

    /* 3. Stateless deterministic team-role allocation (CTF / Freeze Tag / Horde / Co-op) */
    if (mode.ctf) {
        BotObjective::InspectCtfFlags(entityCache_, redFlag_, blueFlag_);
    }
    if (descCount > 0) {
        BotObjective::AssignTeamRoles(teamDescs_.data(), descCount, entityCache_, mode,
                                      redFlag_, blueFlag_, teamAssigns_.data());
    }

    /* 4. Demand-aware round-robin tick across all active bots */
    int32_t losBudget = std::max(4, cfg.los_budget_per_frame);
    int32_t searchBudget = std::max(1, cfg.search_budget_per_frame);
    const uint64_t frameStartUs = bridge.microseconds
                                      ? bridge.microseconds(bridge.user_data)
                                      : DefaultSteadyMicroseconds();
    const uint64_t thinkBudgetUs = static_cast<uint64_t>(std::max(500, cfg.think_budget_us));

    for (size_t step = 0; step < bots_.size(); ++step) {
        const size_t idx = (step + botThinkCursor_) % bots_.size();
        BotAgent &bot = bots_[idx];
        if (!bot.active) {
            continue;
        }

        /* Respect wall-clock think budget for expensive replans while still emitting smooth usercmds */
        const uint64_t nowUs = bridge.microseconds
                                   ? bridge.microseconds(bridge.user_data)
                                   : DefaultSteadyMicroseconds();
        if (nowUs > frameStartUs + thinkBudgetUs) {
            searchBudget = 0;
            losBudget = std::min(losBudget, 2);
        }

        const int32_t ai = assignIdxBySlot_[idx];
        const BotObjective::TeamRoleAssignment *assign =
            (ai >= 0 && static_cast<size_t>(ai) < descCount) ? &teamAssigns_[static_cast<size_t>(ai)] : nullptr;

        TickSingleBot(bot, bridge, cfg, mode, nav, assign, dt, simTime_,
                      losBudget, searchBudget, stats);

        if (cfg.bot_debug > 0) {
            DrawBotDebug(bot, bridge, cfg.bot_debug);
        }

        bot.prevHealth = bot.self.health;
        bot.prevFrags = bot.self.frags;
        bot.wasDead = bot.self.is_dead;
    }

    ++botThinkCursor_;

    /* 5. Deliver queued chat lines respecting typing delay & flood throttle */
    chat_.Tick(bridge, simTime_, cfg.chat_enable);
}

void BotManager::TickSingleBot(BotAgent &bot,
                               const bot_world_bridge_t &bridge,
                               const bot_config_t &cfg,
                               const bot_gamemode_info_t &mode,
                               NavSystem &nav,
                               const BotObjective::TeamRoleAssignment *roleAssign,
                               float dt,
                               float now,
                               int32_t &losBudget,
                               int32_t &searchBudget,
                               bot_nav_stats_t &stats) {
    bot_usercmd_t cmd{};
    cmd.msec = static_cast<uint8_t>(ClampInt(static_cast<int>(mode.frame_time_ms ? mode.frame_time_ms : 25), 1, 200));
    cmd.server_frame = mode.server_frame;

    /* Dead / intermission / spectator handling */
    if (bot.self.is_intermission) {
        if (now >= bot.nextRespawnTapTime) {
            cmd.buttons = BOT_BUTTON_ATTACK;
            bot.nextRespawnTapTime = now + 0.8f;
        }
        if (bridge.emit_usercmd) {
            bridge.emit_usercmd(bridge.user_data, bot.clientNum, &cmd);
        }
        return;
    }

    if (bot.self.is_dead) {
        if (now >= bot.nextRespawnTapTime) {
            cmd.buttons = BOT_BUTTON_ATTACK | BOT_BUTTON_JUMP;
            bot.nextRespawnTapTime = now + 0.55f;
        }
        if (bridge.emit_usercmd) {
            bridge.emit_usercmd(bridge.user_data, bot.clientNum, &cmd);
        }
        return;
    }

    if (bot.self.is_spectator || bot.self.is_frozen) {
        if (bridge.emit_usercmd) {
            bridge.emit_usercmd(bridge.user_data, bot.clientNum, &cmd);
        }
        return;
    }

    const NavGraph &graph = nav.Graph(NavHull::Player);

    /* 1. Perception: PVS/PHS vis cache, multi-point LOS with trace budget, hearing, damage ambush */
    UpdateBotPerception(bot, bridge, entityCache_, mode, visCache_, soundRing_,
                        now, losBudget, &stats);

    /* 2. Projectile & resting-explosive threat scanner (with optional LATEDODGE mistake) */
    const bool underFire = (now - bot.lastDamageTime) < 1.2f || bot.currentEnemyEnt > 0;
    if (underFire) {
        MaybeRollHumanMistake(bot, now, (now - bot.lastDamageTime) < 0.8f);
    }

    const BotCombat::ProjectileThreat threat =
        BotCombat::ScanProjectileThreats(bridge, bot.self, entityCache_);
    if (threat.active && bot.rng.NextFloat01() <= bot.traits.dodgeSkill + 0.25f) {
        if (bot.activeMistake == MistakeKind::LateDodge && now < bot.mistakeUntilTime) {
            if (!bot.dodgePending) {
                bot.dodgePending = true;
                bot.pendingDodgeDir = threat.dodgeDir;
                bot.dodgeDelayUntilTime = now + 0.22f;
            }
        } else {
            bot.dodgeDir = threat.dodgeDir;
            bot.dodgeUntilTime = now + 0.30f;
            bot.dodgePending = false;
        }
    }
    if (bot.dodgePending && now >= bot.dodgeDelayUntilTime) {
        bot.dodgeDir = bot.pendingDodgeDir;
        bot.dodgeUntilTime = now + 0.26f;
        bot.dodgePending = false;
    }

    /* 3. Contextual weapon selection & switching */
    const WeaponKind currentWeapon = weapons_.FromWeaponItemId(bot.self.weapon);
    const EnemyMemorySlot *enemy = nullptr;
    for (uint32_t i = 0; i < bot.enemyCount; ++i) {
        if (bot.enemies[i].entnum == bot.currentEnemyEnt) {
            enemy = &bot.enemies[i];
            break;
        }
    }

    const float targetDist = enemy ? Dist(Vec3{bot.self.origin}, enemy->lastSeenPos)
                                   : bot.traits.combatPreferredRange;
    const float targetHp = enemy ? enemy->lastHealth : 100.0f;
    const bool targetAirborne = enemy ? !enemy->onGround : false;

    /* Count nearby enemies clustered around primary target for splash weapon bonus */
    int32_t clusterCount = enemy ? 1 : 0;
    if (enemy) {
        for (uint32_t i = 0; i < bot.enemyCount; ++i) {
            if (bot.enemies[i].entnum != enemy->entnum &&
                DistSq(bot.enemies[i].lastSeenPos, enemy->lastSeenPos) < 160.0f * 160.0f) {
                ++clusterCount;
            }
        }
    }

    BotCombat::WeaponChoice choice = BotCombat::SelectBestWeapon(
        bot.self, currentWeapon, targetDist, targetHp, targetAirborne,
        clusterCount, bot.traits, weapons_, mode);

    /* Apply bounded WRONGWEAPON human mistake under stress (suboptimal owned weapon) */
    if (bot.activeMistake == MistakeKind::WrongWeapon && now < bot.mistakeUntilTime) {
        if (bot.mistakeWeapon == WeaponKind::None) {
            const bool inf = (mode.dmflags & BOT_DMFLAG_INFINITE_AMMO) != 0;
            for (WeaponKind alt : {WeaponKind::Blaster, WeaponKind::Shotgun, WeaponKind::Machinegun}) {
                if (alt != choice.weapon && weapons_.HasWeaponAndAmmo(bot.self, alt, mode.is_rerelease, inf)) {
                    bot.mistakeWeapon = alt;
                    break;
                }
            }
        }
        if (bot.mistakeWeapon != WeaponKind::None) {
            choice.weapon = bot.mistakeWeapon;
        }
    }

    bot.desiredWeapon = choice.weapon;
    bot.desiredCadence = choice.cadence;
    if (choice.weapon != WeaponKind::None && choice.weapon != currentWeapon &&
        (now - bot.lastWeaponSwitchTime) > 0.60f && bridge.set_weapon) {
        const int32_t wid = weapons_.WeaponItemId(choice.weapon);
        if (wid > 0) {
            bridge.set_weapon(bridge.user_data, bot.entnum, wid, false);
            bot.lastWeaponSwitchTime = now;
            if (!mode.is_rerelease) {
                bot.pendingSwitchWeapon = choice.weapon;
                bot.pendingSwitchTime = now;
            }
        }
    }

    /* 4. Utility tactical planner (single-source cost fields, objectives, combat retreat, roam) */
    UpdateBotTactics(bot, graph, nav.Query(), bridge, entityCache_, weapons_, mode,
                     roleAssign, itemTracker_, now, searchBudget, &stats);

    /* 5. Decoupled movement & survival guards (routing continues while fighting!) */
    const bool combatStrafing = (enemy != nullptr && enemy->losVisible);
    const Vec3 strafeCenter = enemy ? enemy->lastSeenPos : Vec3{};
    const MovementOutput moveOut = UpdateBotMovement(
        bot, graph, bridge, entityCache_, mode, reservations_,
        strafeCenter, combatStrafing, dt, now);

    if (moveOut.requestReplan) {
        bot.nextReplanTime = 0.0f;
        bot.needsPathSearch = true;
    }
    if (moveOut.triggerTargetEnt > 0 && bridge.trigger_edict) {
        bridge.trigger_edict(bridge.user_data, bot.entnum, moveOut.triggerTargetEnt);
    }

    /* 6. Human aim physics (belief lag, lead, spring-damper turn, tremor, settle, route look-ahead) */
    const WeaponKind activeWk = (currentWeapon != WeaponKind::None) ? currentWeapon : bot.desiredWeapon;
    const WeaponSpec &activeSpec = weapons_.Spec(activeWk);
    const AimOutput aimOut = UpdateBotAim(
        bot, activeSpec, moveOut.routeLookPoint, moveOut.hasRouteLook, dt, now,
        mode.gravity > 1.0f ? mode.gravity : kDefaultGravity);

    /* 7. Stateless BotCombat shot safety & trigger cadence */
    uint8_t buttons = moveOut.buttons;
    if (aimOut.hasCombatTarget && aimOut.settledInFireCone && enemy) {
        const bool doorwaySuppress = !aimOut.losFresh &&
                                     (now - enemy->lastSeenTime) < 0.75f &&
                                     activeSpec.isExplosive &&
                                     bot.traits.aggression > 0.55f;
        if (aimOut.losFresh || doorwaySuppress) {
            /* Check trigger cadence readiness BEFORE running expensive shot-safety traces */
            bool cadenceReady = false;
            bool startNewBurst = false;
            switch (bot.desiredCadence) {
            case TriggerCadence::Hold:
                cadenceReady = true;
                break;
            case TriggerCadence::Burst:
                if (now < bot.burstUntilTime) {
                    cadenceReady = true;
                } else if (now >= bot.nextBurstTime) {
                    cadenceReady = true;
                    startNewBurst = true;
                }
                break;
            case TriggerCadence::TapWhenSettled:
                if ((now - bot.lastFireTime) >= activeSpec.fireInterval * 0.85f) {
                    cadenceReady = true;
                }
                break;
            }

            if (cadenceReady) {
                const Vec3 muzzle = EyePosOf(bot.self);
                const BotCombat::ShotSafetyResult safety = BotCombat::EvaluateShotSafety(
                    bridge, bot.self, activeSpec, muzzle, aimOut.aimDirection,
                    enemy->entnum, enemy->visibleAimPoint, entityCache_, mode, doorwaySuppress);

                if (safety.safe) {
                    if (startNewBurst) {
                        bot.burstUntilTime = now + bot.rng.Range(0.28f, 0.55f);
                        bot.nextBurstTime = bot.burstUntilTime + bot.rng.Range(0.08f, 0.18f);
                    }
                    buttons |= BOT_BUTTON_ATTACK;
                    if ((now - bot.lastFireTime) >= activeSpec.fireInterval * 0.75f) {
                        ApplyAimRecoilImpulse(bot, activeSpec);
                        bot.lastFireTime = now;
                    }
                }
            }
        }
    }

    /* 8. Emit real Quake II usercmd_t (CRITICAL: subtract delta_angles per Q2 pmove contract!) */
    cmd.buttons = buttons;
    cmd.forwardmove = moveOut.forwardMove;
    cmd.sidemove = moveOut.sideMove;
    cmd.angles[0] = AngleNormalize180(aimOut.desiredViewAngles.x - bot.self.delta_angles[0]);
    cmd.angles[1] = AngleNormalize180(aimOut.desiredViewAngles.y - bot.self.delta_angles[1]);
    cmd.angles[2] = 0.0f;

    if (bridge.emit_usercmd) {
        bridge.emit_usercmd(bridge.user_data, bot.clientNum, &cmd);
    }
    (void)cfg;
}

void BotManager::DrawBotDebug(const BotAgent &bot, const bot_world_bridge_t &bridge, int32_t mode) const {
    if (!bridge.debug_line || !bridge.debug_text) {
        return;
    }
    const Vec3 pos = Vec3{bot.self.origin} + Vec3{0.0f, 0.0f, 40.0f};
    float pArr[3];
    pos.ToArray(pArr);

    char label[96];
    std::snprintf(label, sizeof(label), "%s [%.1f %s] %s hp=%d",
                  bot.name, bot.traits.effectiveSkill, bot.styleName,
                  GoalTypeName(bot.goalType), bot.self.health);
    bridge.debug_text(bridge.user_data, pArr, label, 0.75f, 0xFF80F0FFu, 0.08f, false);

    if (mode >= 1 && bot.path.Valid() && bot.waypointIdx < bot.path.waypoints.size()) {
        Vec3 prev = Vec3{bot.self.origin};
        for (size_t i = bot.waypointIdx; i < bot.path.waypoints.size(); ++i) {
            const Vec3 next = bot.path.waypoints[i].pos + Vec3{0.0f, 0.0f, 10.0f};
            float a[3], b[3];
            prev.ToArray(a);
            next.ToArray(b);
            bridge.debug_line(bridge.user_data, a, b, 0xFF40FF60u, 0.08f, true);
            prev = next;
        }
    }
    if (mode >= 2 && bot.currentEnemyEnt > 0) {
        for (uint32_t i = 0; i < bot.enemyCount; ++i) {
            if (bot.enemies[i].entnum == bot.currentEnemyEnt) {
                float a[3], b[3];
                EyePosOf(bot.self).ToArray(a);
                bot.enemies[i].visibleAimPoint.ToArray(b);
                const uint32_t col = bot.enemies[i].losFresh ? 0xFF3030FFu : 0xFF30A0FFu;
                bridge.debug_line(bridge.user_data, a, b, col, 0.08f, true);
                break;
            }
        }
    }
}

uint32_t BotManager::FormatStatus(char *buf, size_t bufSize,
                                  const char *mapName, uint32_t registeredEdicts,
                                  bool navReady) const {
    if (!buf || bufSize == 0) {
        return 0;
    }
    int pos = std::snprintf(
        buf, bufSize,
        "fnTech2 Bot Subsystem: map=%s active_bots=%u registered_edicts=%u nav_ready=%s\n",
        (mapName && mapName[0]) ? mapName : "<none>",
        activeCount_,
        registeredEdicts,
        navReady ? "yes" : "no");
    if (pos < 0) return 0;
    size_t used = std::min(static_cast<size_t>(pos), bufSize - 1);

    for (const auto &b : bots_) {
        if (!b.active || used + 128 >= bufSize) {
            continue;
        }
        const size_t rem = bufSize - used;
        const int w = std::snprintf(
            buf + used, rem,
            "  slot=%2d %-14s skill=%.2f style=%-10s hp=%3d ar=%3d frags=%3d goal=%-9s enemy=%d team=%d role=%s\n",
            b.clientNum, b.name, b.traits.effectiveSkill, b.styleName,
            b.self.health, b.self.armor_value, b.self.frags,
            GoalTypeName(b.goalType), b.currentEnemyEnt,
            b.self.team > 0 ? b.self.team : b.preferredTeam,
            TeamRoleName(b.teamRole));
        if (w > 0) {
            used += std::min(static_cast<size_t>(w), rem - 1);
        }
    }
    return static_cast<uint32_t>(used);
}

} // namespace fntech2::bot
