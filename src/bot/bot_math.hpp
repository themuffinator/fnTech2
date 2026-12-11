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

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fntech2::bot {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kDeg2Rad = kPi / 180.0f;
inline constexpr float kRad2Deg = 180.0f / kPi;

/* Authoritative Quake II player physics & hull constants */
inline constexpr float kStepSize = 18.0f;
inline constexpr float kMinStepNormal = 0.7f;
inline constexpr float kDefaultGravity = 800.0f;
inline constexpr float kJumpVelocity = 270.0f;
inline constexpr float kMaxRunSpeed = 300.0f;
inline constexpr float kDuckSpeed = 100.0f;
inline constexpr float kStopSpeed = 100.0f;
inline constexpr float kGroundAccel = 10.0f;
inline constexpr float kWaterAccel = 10.0f;
inline constexpr float kWaterSpeed = 400.0f;
inline constexpr float kGroundFriction = 6.0f;
inline constexpr float kWaterFriction = 1.0f;
inline constexpr float kPlayerHalfWidth = 16.0f;
inline constexpr float kPlayerMinsZ = -24.0f;
inline constexpr float kPlayerStandMaxsZ = 32.0f;
inline constexpr float kPlayerCrouchMaxsZ = 4.0f;
inline constexpr float kPlayerStandHeight = kPlayerStandMaxsZ - kPlayerMinsZ;   /* 56u */
inline constexpr float kPlayerCrouchHeight = kPlayerCrouchMaxsZ - kPlayerMinsZ; /* 28u */
inline constexpr float kEyeHeightStand = 22.0f;
inline constexpr float kEyeHeightCrouch = -2.0f;

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    constexpr Vec2() = default;
    constexpr Vec2(float x_, float y_) : x(x_), y(y_) {}

    constexpr Vec2 operator+(const Vec2 &o) const { return {x + o.x, y + o.y}; }
    constexpr Vec2 operator-(const Vec2 &o) const { return {x - o.x, y - o.y}; }
    constexpr Vec2 operator*(float s) const { return {x * s, y * s}; }
    constexpr float Dot(const Vec2 &o) const { return x * o.x + y * o.y; }
    constexpr float LengthSq() const { return x * x + y * y; }
    float Length() const { return std::sqrt(LengthSq()); }
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    constexpr Vec3() = default;
    constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    explicit constexpr Vec3(const float v[3]) : x(v[0]), y(v[1]), z(v[2]) {}

    void ToArray(float out[3]) const {
        out[0] = x;
        out[1] = y;
        out[2] = z;
    }

    float &operator[](int idx) { return idx == 0 ? x : (idx == 1 ? y : z); }
    float operator[](int idx) const { return idx == 0 ? x : (idx == 1 ? y : z); }

    constexpr Vec3 operator+(const Vec3 &o) const { return {x + o.x, y + o.y, z + o.z}; }
    constexpr Vec3 operator-(const Vec3 &o) const { return {x - o.x, y - o.y, z - o.z}; }
    constexpr Vec3 operator-() const { return {-x, -y, -z}; }
    constexpr Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    constexpr Vec3 operator/(float s) const { return {x / s, y / s, z / s}; }

    Vec3 &operator+=(const Vec3 &o) { x += o.x; y += o.y; z += o.z; return *this; }
    Vec3 &operator-=(const Vec3 &o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
    Vec3 &operator*=(float s) { x *= s; y *= s; z *= s; return *this; }

    constexpr float Dot(const Vec3 &o) const { return x * o.x + y * o.y + z * o.z; }
    constexpr Vec3 Cross(const Vec3 &o) const {
        return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x};
    }

    constexpr float LengthSq() const { return x * x + y * y + z * z; }
    float Length() const { return std::sqrt(LengthSq()); }
    constexpr float Length2DSq() const { return x * x + y * y; }
    float Length2D() const { return std::sqrt(Length2DSq()); }

    Vec3 Normalized(float eps = 1e-6f) const {
        const float lenSq = LengthSq();
        if (lenSq <= eps * eps) {
            return {};
        }
        const float inv = 1.0f / std::sqrt(lenSq);
        return {x * inv, y * inv, z * inv};
    }

    Vec3 Normalized2D(float eps = 1e-6f) const {
        const float lenSq = Length2DSq();
        if (lenSq <= eps * eps) {
            return {};
        }
        const float inv = 1.0f / std::sqrt(lenSq);
        return {x * inv, y * inv, 0.0f};
    }
};

inline constexpr Vec3 kPlayerMins{-kPlayerHalfWidth, -kPlayerHalfWidth, kPlayerMinsZ};
inline constexpr Vec3 kPlayerStandMaxs{kPlayerHalfWidth, kPlayerHalfWidth, kPlayerStandMaxsZ};
inline constexpr Vec3 kPlayerCrouchMaxs{kPlayerHalfWidth, kPlayerHalfWidth, kPlayerCrouchMaxsZ};

inline float Clamp(float v, float lo, float hi) {
    return std::max(lo, std::min(hi, v));
}

inline int ClampInt(int v, int lo, int hi) {
    return std::max(lo, std::min(hi, v));
}

inline float Lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

inline Vec3 Lerp(const Vec3 &a, const Vec3 &b, float t) {
    return a + (b - a) * t;
}

inline float DistSq(const Vec3 &a, const Vec3 &b) {
    return (a - b).LengthSq();
}

inline float Dist(const Vec3 &a, const Vec3 &b) {
    return (a - b).Length();
}

inline float Dist2DSq(const Vec3 &a, const Vec3 &b) {
    return (a - b).Length2DSq();
}

inline float Dist2D(const Vec3 &a, const Vec3 &b) {
    return (a - b).Length2D();
}

/* Wrap angle into [-180, 180) */
inline float AngleNormalize180(float deg) {
    float a = std::fmod(deg + 180.0f, 360.0f);
    if (a < 0.0f) {
        a += 360.0f;
    }
    return a - 180.0f;
}

inline float AngleDelta(float targetDeg, float currentDeg) {
    return AngleNormalize180(targetDeg - currentDeg);
}

/* Reflect a value cleanly off [lo, hi] bounds (for skill variance without clamping piles) */
inline float ReflectInRange(float v, float lo, float hi) {
    if (hi <= lo) {
        return lo;
    }
    const float span = hi - lo;
    float rel = v - lo;
    const float period = 2.0f * span;
    rel = std::fmod(rel, period);
    if (rel < 0.0f) {
        rel += period;
    }
    if (rel > span) {
        rel = period - rel;
    }
    return lo + rel;
}

/* Quake II angle conventions: angles = {pitch, yaw, roll} in degrees */
inline void AngleVectors(const Vec3 &angles, Vec3 *forward, Vec3 *right, Vec3 *up) {
    const float sy = std::sin(angles.y * kDeg2Rad);
    const float cy = std::cos(angles.y * kDeg2Rad);
    const float sp = std::sin(angles.x * kDeg2Rad);
    const float cp = std::cos(angles.x * kDeg2Rad);
    const float sr = std::sin(angles.z * kDeg2Rad);
    const float cr = std::cos(angles.z * kDeg2Rad);

    if (forward) {
        *forward = {cp * cy, cp * sy, -sp};
    }
    if (right) {
        *right = {(-sr * sp * cy) + (cr * sy),
                  (-sr * sp * sy) + (-cr * cy),
                  -sr * cp};
    }
    if (up) {
        *up = {(cr * sp * cy) + (sr * sy),
               (cr * sp * sy) + (-sr * cy),
               cr * cp};
    }
}

inline Vec3 VectorToAngles(const Vec3 &dir) {
    const float horiz = dir.Length2D();
    float yaw = 0.0f;
    float pitch = 0.0f;
    if (horiz < 1e-6f) {
        pitch = (dir.z > 0.0f) ? -90.0f : 90.0f;
    } else {
        yaw = std::atan2(dir.y, dir.x) * kRad2Deg;
        pitch = -std::atan2(dir.z, horiz) * kRad2Deg;
    }
    return {AngleNormalize180(pitch), AngleNormalize180(yaw), 0.0f};
}

inline Vec3 ClosestPointOnSegment(const Vec3 &p, const Vec3 &a, const Vec3 &b, float *outT = nullptr) {
    const Vec3 ab = b - a;
    const float denom = ab.LengthSq();
    float t = 0.0f;
    if (denom > 1e-8f) {
        t = Clamp((p - a).Dot(ab) / denom, 0.0f, 1.0f);
    }
    if (outT) {
        *outT = t;
    }
    return a + ab * t;
}

inline bool AabbOverlap(const Vec3 &aMin, const Vec3 &aMax, const Vec3 &bMin, const Vec3 &bMax) {
    return aMin.x <= bMax.x && aMax.x >= bMin.x &&
           aMin.y <= bMax.y && aMax.y >= bMin.y &&
           aMin.z <= bMax.z && aMax.z >= bMin.z;
}

/* Deterministic splitmix64 / xorshift32 PRNG for reproducible simulation & tests */
struct FastRng {
    uint32_t state = 0x9E3779B9u;

    explicit constexpr FastRng(uint32_t seed = 0x9E3779B9u)
        : state(seed ? seed : 0x9E3779B9u) {}

    uint32_t NextU32() {
        uint32_t x = state;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state = x ? x : 0x6D2B79F5u;
        return state;
    }

    float NextFloat01() {
        return static_cast<float>(NextU32() >> 8) * (1.0f / 16777216.0f);
    }

    float NextSigned() {
        return NextFloat01() * 2.0f - 1.0f;
    }

    float Range(float lo, float hi) {
        return lo + (hi - lo) * NextFloat01();
    }

    uint32_t Uniform(uint32_t bound) {
        return bound ? (NextU32() % bound) : 0u;
    }
};

/* FNV-1a 64-bit hash for geometry / cache keys */
struct Hash64 {
    uint64_t value = 14695981039346656037ULL;

    void MixBytes(const void *data, size_t len) {
        const auto *p = static_cast<const uint8_t *>(data);
        for (size_t i = 0; i < len; ++i) {
            value ^= static_cast<uint64_t>(p[i]);
            value *= 1099511628211ULL;
        }
    }

    void MixU32(uint32_t v) { MixBytes(&v, sizeof(v)); }
    void MixI32(int32_t v) { MixBytes(&v, sizeof(v)); }
    void MixFloat(float v) {
        if (v == 0.0f) {
            v = 0.0f; /* normalize -0.0f */
        }
        MixBytes(&v, sizeof(v));
    }
};

} // namespace fntech2::bot
