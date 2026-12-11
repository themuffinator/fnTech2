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

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <limits>

namespace fntech2::bot {

inline uint64_t DefaultSteadyMicroseconds() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

/*
 * 257-bucket quarter-millisecond frame-time histogram + cumulative NavStats.
 * Bucket i (0..255) covers [i * 0.25ms, (i + 1) * 0.25ms).
 * Bucket 256 is overflow (>= 64.00ms).
 * Zero allocations; O(1) sample record; O(257) percentile query.
 */
class BotProfiler {
public:
    static constexpr uint32_t kBucketCount = BOT_HISTOGRAM_BUCKETS;
    static constexpr uint32_t kBucketWidthUs = 250u; /* 0.25 ms */

    BotProfiler() { Reset(); }

    void Reset() {
        buckets_.fill(0);
        sampleCount_ = 0;
        totalUs_ = 0;
        minUs_ = std::numeric_limits<uint32_t>::max();
        maxUs_ = 0;
        navStats_ = {};
    }

    /* Reset frame histogram & query counters while preserving loaded-map nav topology metadata */
    void ResetSamples() {
        buckets_.fill(0);
        sampleCount_ = 0;
        totalUs_ = 0;
        minUs_ = std::numeric_limits<uint32_t>::max();
        maxUs_ = 0;
        navStats_.path_searches = 0;
        navStats_.quick_rejects = 0;
        navStats_.nodes_expanded = 0;
        navStats_.field_searches = 0;
        navStats_.search_ticks = 0;
        navStats_.los_traces = 0;
        navStats_.pvs_cache_hits = 0;
        navStats_.pvs_cache_misses = 0;
    }

    void RecordFrameUs(uint32_t elapsedUs) {
        const uint32_t bucket = std::min(kBucketCount - 1u, elapsedUs / kBucketWidthUs);
        ++buckets_[bucket];
        ++sampleCount_;
        totalUs_ += elapsedUs;
        if (elapsedUs < minUs_) {
            minUs_ = elapsedUs;
        }
        if (elapsedUs > maxUs_) {
            maxUs_ = elapsedUs;
        }
    }

    float PercentileMs(float fraction) const {
        if (sampleCount_ == 0) {
            return 0.0f;
        }
        const float clamped = std::max(0.0f, std::min(1.0f, fraction));
        uint64_t target = static_cast<uint64_t>(clamped * static_cast<float>(sampleCount_));
        if (target == 0 && clamped > 0.0f) {
            target = 1;
        }
        if (target > sampleCount_) {
            target = sampleCount_;
        }
        uint64_t accum = 0;
        for (uint32_t i = 0; i < kBucketCount; ++i) {
            accum += buckets_[i];
            if (accum >= target) {
                /* Upper bound of quarter-ms bucket (or exact maxUs on overflow) */
                if (i == kBucketCount - 1u) {
                    return static_cast<float>(maxUs_) * 0.001f;
                }
                const float upperMs = static_cast<float>(i + 1u) * 0.25f;
                const float maxMs = static_cast<float>(maxUs_) * 0.001f;
                return std::min(upperMs, maxMs);
            }
        }
        return static_cast<float>(maxUs_) * 0.001f;
    }

    bot_nav_stats_t &Nav() { return navStats_; }
    const bot_nav_stats_t &Nav() const { return navStats_; }

    void Export(bot_profile_stats_t &out, uint32_t activeBots, uint32_t registeredEdicts) const {
        for (uint32_t i = 0; i < kBucketCount; ++i) {
            out.histogram[i] = buckets_[i];
        }
        out.sample_count = sampleCount_;
        out.total_us = totalUs_;
        out.min_us = (sampleCount_ > 0) ? minUs_ : 0u;
        out.max_us = maxUs_;
        out.p50_ms = PercentileMs(0.50f);
        out.p95_ms = PercentileMs(0.95f);
        out.p99_ms = PercentileMs(0.99f);
        out.max_ms = static_cast<float>(maxUs_) * 0.001f;
        out.avg_ms = (sampleCount_ > 0)
            ? (static_cast<float>(static_cast<double>(totalUs_) / static_cast<double>(sampleCount_)) * 0.001f)
            : 0.0f;
        out.active_bots = activeBots;
        out.registered_edicts = registeredEdicts;
        out.nav = navStats_;
    }

private:
    std::array<uint32_t, kBucketCount> buckets_{};
    uint64_t sampleCount_ = 0;
    uint64_t totalUs_ = 0;
    uint32_t minUs_ = std::numeric_limits<uint32_t>::max();
    uint32_t maxUs_ = 0;
    bot_nav_stats_t navStats_{};
};

} // namespace fntech2::bot
