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

#include "server/bot_api.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace fntech2::bot {

/* Strongly-typed generation-stamped handle (32-bit compact value) */
template <typename Tag>
struct GenHandle {
    uint32_t packed = 0; /* low 16: index+1 (0=invalid), high 16: generation */

    static constexpr uint32_t kIndexMask = 0xFFFFu;

    constexpr GenHandle() = default;
    constexpr GenHandle(uint16_t index, uint16_t generation)
        : packed((static_cast<uint32_t>(generation) << 16) | (static_cast<uint32_t>(index) + 1u)) {}

    constexpr bool Valid() const { return (packed & kIndexMask) != 0; }
    constexpr uint16_t Index() const { return static_cast<uint16_t>((packed & kIndexMask) - 1u); }
    constexpr uint16_t Generation() const { return static_cast<uint16_t>(packed >> 16); }

    constexpr bool operator==(GenHandle o) const { return packed == o.packed; }
    constexpr bool operator!=(GenHandle o) const { return packed != o.packed; }
};

struct BotSlotTag {};
struct NavPortalTag {};
struct NavGoalTag {};

using BotHandle = GenHandle<BotSlotTag>;
using PortalHandle = GenHandle<NavPortalTag>;
using GoalHandle = GenHandle<NavGoalTag>;

/* Zero-allocation contiguous fixed-capacity vector for hot paths */
template <typename T, size_t Capacity>
class FixedVec {
public:
    constexpr size_t Size() const { return count_; }
    constexpr size_t MaxCapacity() const { return Capacity; }
    constexpr bool Empty() const { return count_ == 0; }
    constexpr bool Full() const { return count_ >= Capacity; }

    void Clear() { count_ = 0; }

    bool PushBack(const T &item) {
        if (count_ >= Capacity) {
            return false;
        }
        data_[count_++] = item;
        return true;
    }

    template <typename... Args>
    T *EmplaceBack(Args &&...args) {
        if (count_ >= Capacity) {
            return nullptr;
        }
        T &slot = data_[count_++];
        slot = T{static_cast<Args &&>(args)...};
        return &slot;
    }

    void PopBack() {
        if (count_ > 0) {
            --count_;
        }
    }

    void EraseSwap(size_t idx) {
        if (idx >= count_) {
            return;
        }
        --count_;
        if (idx < count_) {
            data_[idx] = data_[count_];
        }
    }

    T &operator[](size_t idx) { return data_[idx]; }
    const T &operator[](size_t idx) const { return data_[idx]; }
    T &Back() { return data_[count_ - 1]; }
    const T &Back() const { return data_[count_ - 1]; }
    T *Data() { return data_.data(); }
    const T *Data() const { return data_.data(); }

    T *begin() { return data_.data(); }
    T *end() { return data_.data() + count_; }
    const T *begin() const { return data_.data(); }
    const T *end() const { return data_.data() + count_; }

private:
    std::array<T, Capacity> data_{};
    size_t count_ = 0;
};

/* Fixed-capacity generation-checked slot pool */
template <typename T, typename HandleT, size_t Capacity>
class HandlePool {
public:
    HandlePool() { Clear(); }

    void Clear() {
        active_.fill(false);
        generations_.fill(1);
        count_ = 0;
    }

    HandleT Allocate(T **outPtr = nullptr) {
        for (size_t i = 0; i < Capacity; ++i) {
            if (!active_[i]) {
                active_[i] = true;
                items_[i] = T{};
                ++count_;
                if (outPtr) {
                    *outPtr = &items_[i];
                }
                return HandleT{static_cast<uint16_t>(i), generations_[i]};
            }
        }
        if (outPtr) {
            *outPtr = nullptr;
        }
        return HandleT{};
    }

    bool Free(HandleT h) {
        if (!IsAlive(h)) {
            return false;
        }
        const uint16_t idx = h.Index();
        active_[idx] = false;
        ++generations_[idx];
        if (generations_[idx] == 0) {
            generations_[idx] = 1;
        }
        --count_;
        return true;
    }

    bool IsAlive(HandleT h) const {
        if (!h.Valid()) {
            return false;
        }
        const uint16_t idx = h.Index();
        return idx < Capacity && active_[idx] && generations_[idx] == h.Generation();
    }

    T *Get(HandleT h) {
        return IsAlive(h) ? &items_[h.Index()] : nullptr;
    }

    const T *Get(HandleT h) const {
        return IsAlive(h) ? &items_[h.Index()] : nullptr;
    }

    size_t ActiveCount() const { return count_; }

private:
    std::array<T, Capacity> items_{};
    std::array<uint16_t, Capacity> generations_{};
    std::array<bool, Capacity> active_{};
    size_t count_ = 0;
};

/*
 * O(1) registered-edict directory replacing legacy linear registered_edicts[].
 * Supports instant registration, unregistration, category bitmasks, and dense
 * iteration with zero per-frame allocations.
 */
class EdictRegistry {
public:
    EdictRegistry() { Clear(); }

    void Clear() {
        slotByEdict_.fill(-1);
        categoriesByEdict_.fill(0);
        denseCount_ = 0;
    }

    bool Register(int32_t entnum, uint32_t categories = BOT_ENTCAT_NONE) {
        if (entnum < 0 || entnum >= BOT_MAX_EDICTS) {
            return false;
        }
        const int16_t existing = slotByEdict_[static_cast<size_t>(entnum)];
        if (existing >= 0) {
            categoriesByEdict_[static_cast<size_t>(entnum)] = categories;
            return true;
        }
        if (denseCount_ >= BOT_MAX_EDICTS) {
            return false;
        }
        slotByEdict_[static_cast<size_t>(entnum)] = static_cast<int16_t>(denseCount_);
        denseEdicts_[denseCount_++] = static_cast<uint16_t>(entnum);
        categoriesByEdict_[static_cast<size_t>(entnum)] = categories;
        return true;
    }

    bool Unregister(int32_t entnum) {
        if (entnum < 0 || entnum >= BOT_MAX_EDICTS) {
            return false;
        }
        const int16_t slot = slotByEdict_[static_cast<size_t>(entnum)];
        if (slot < 0) {
            return false;
        }
        --denseCount_;
        if (static_cast<uint32_t>(slot) < denseCount_) {
            const uint16_t movedEnt = denseEdicts_[denseCount_];
            denseEdicts_[static_cast<size_t>(slot)] = movedEnt;
            slotByEdict_[movedEnt] = slot;
        }
        slotByEdict_[static_cast<size_t>(entnum)] = -1;
        categoriesByEdict_[static_cast<size_t>(entnum)] = 0;
        return true;
    }

    bool Contains(int32_t entnum) const {
        if (entnum < 0 || entnum >= BOT_MAX_EDICTS) {
            return false;
        }
        return slotByEdict_[static_cast<size_t>(entnum)] >= 0;
    }

    void SetCategories(int32_t entnum, uint32_t categories) {
        if (entnum >= 0 && entnum < BOT_MAX_EDICTS) {
            categoriesByEdict_[static_cast<size_t>(entnum)] = categories;
        }
    }

    uint32_t Categories(int32_t entnum) const {
        if (entnum < 0 || entnum >= BOT_MAX_EDICTS) {
            return 0;
        }
        return categoriesByEdict_[static_cast<size_t>(entnum)];
    }

    uint32_t Count() const { return denseCount_; }
    const uint16_t *Data() const { return denseEdicts_.data(); }

private:
    std::array<int16_t, BOT_MAX_EDICTS> slotByEdict_{};
    std::array<uint16_t, BOT_MAX_EDICTS> denseEdicts_{};
    std::array<uint32_t, BOT_MAX_EDICTS> categoriesByEdict_{};
    uint32_t denseCount_ = 0;
};

} // namespace fntech2::bot
