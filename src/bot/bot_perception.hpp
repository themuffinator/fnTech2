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

#include "bot_state.hpp"

#include <array>
#include <cstdint>

namespace fntech2::bot {

/*
 * 64-slot LRU/direct-mapped cache of decompressed BSP PVS/PHS visibility rows.
 * Avoids repeated RLE decompression during multi-bot perception checks.
 */
class VisRowCache {
public:
    static constexpr size_t kSlots = 64;

    void Clear();

    bool InVis(const bot_world_bridge_t &bridge,
               const Vec3 &p1,
               const Vec3 &p2,
               bool phs,
               bot_nav_stats_t *stats);

    bool InVisFromCluster(const bot_world_bridge_t &bridge,
                          int32_t c1,
                          int32_t area1,
                          const Vec3 &p1Fallback,
                          const Vec3 &p2,
                          bool phs,
                          bot_nav_stats_t *stats);

private:
    struct Tag {
        int32_t     cluster = -1;
        bool        phs = false;
        uint32_t    stamp = 0;
        size_t      rowBytes = 0;
    };

    int FetchRowSlot(const bot_world_bridge_t &bridge,
                     int32_t cluster,
                     bool phs,
                     bot_nav_stats_t *stats);

    /* SoA layout keeps the 64-entry tag scan contiguous in L1 instead of striding 8 KiB */
    std::array<Tag, kSlots> tags_{};
    std::array<std::array<uint8_t, BOT_VIS_MAX_BYTES>, kSlots> bits_{};
    uint32_t stampCounter_ = 0;
};

/* Fixed-size hearing ring buffer fed from SV_Bot_OnSound */
struct HeardSoundEntry {
    Vec3        origin{};
    int32_t     entnum = -1;
    float       time = -100.0f;
    float       radius = 512.0f;
    float       priority = 1.0f;
    bool        isWeaponFire = false;
    bool        isPickup = false;
};

class BotSoundRing {
public:
    static constexpr size_t kCapacity = 64;

    void Clear();
    void Push(const bot_sound_event_t &ev, float now);

    const std::array<HeardSoundEntry, kCapacity> &Entries() const { return entries_; }
    float NewestTime() const { return newestTime_; }

private:
    std::array<HeardSoundEntry, kCapacity> entries_{};
    uint32_t head_ = 0;
    float newestTime_ = -100.0f;
};

/*
 * Multi-point cover-peeking visibility check (chest -> head -> pelvis -> inset shoulders/hips).
 * Short-circuits on first clear point and consumes from losBudgetRemaining.
 */
bool CheckMultiPointVisibility(const bot_world_bridge_t &bridge,
                               const Vec3 &eyePos,
                               int32_t viewerEntnum,
                               const bot_entity_snapshot_t &target,
                               int32_t &losBudgetRemaining,
                               bot_nav_stats_t *stats,
                               Vec3 &outAimPoint);

/*
 * Update one bot's visual memory, hearing orientation, damage ambush reaction,
 * and select the highest-priority enemy target.
 */
void UpdateBotPerception(BotAgent &bot,
                         const bot_world_bridge_t &bridge,
                         const EntityFrameCache &cache,
                         const bot_gamemode_info_t &mode,
                         VisRowCache &visCache,
                         const BotSoundRing &soundRing,
                         float now,
                         int32_t &losBudgetRemaining,
                         bot_nav_stats_t *stats);

} // namespace fntech2::bot
