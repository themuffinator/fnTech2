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
#include <cstdint>

namespace fntech2::bot {

/* Canonical weapon taxonomy spanning Q2 base + Xatrix + Rogue + Rerelease */
enum class WeaponKind : uint8_t {
    None = 0,
    Blaster,
    Shotgun,
    SuperShotgun,
    Machinegun,
    Chaingun,
    HandGrenade,
    GrenadeLauncher,
    RocketLauncher,
    HyperBlaster,
    Railgun,
    Bfg10k,
    Chainfist,
    IonRipper,
    Phalanx,
    EtfRifle,
    ProxLauncher,
    PlasmaBeam,
    Disruptor,
    Count
};

inline constexpr size_t kWeaponCount = static_cast<size_t>(WeaponKind::Count);

enum class TriggerCadence : uint8_t {
    Hold = 0,
    Burst,
    TapWhenSettled
};

struct WeaponSpec {
    WeaponKind      kind = WeaponKind::None;
    const char     *classname = "";
    const char     *ammoClassname = "";
    const char     *shortName = "";
    int32_t         ammoPerShot = 0;
    float           fireInterval = 0.5f;
    float           projectileSpeed = 0.0f;    /* 0 = hitscan */
    float           projectileGravity = 0.0f;  /* >0 for ballistic arcs */
    float           projectileRadius = 0.0f;
    float           directDamage = 15.0f;
    float           splashRadius = 0.0f;
    float           selfSplashDamage = 0.0f;
    float           idealMinRange = 0.0f;
    float           idealMaxRange = 600.0f;
    float           basePower = 1.0f;
    bool            isHitscan = false;
    bool            isPiercing = false;
    bool            isExplosive = false;
    bool            isMelee = false;
    bool            unsafeUnderwater = false;
    TriggerCadence  cadence = TriggerCadence::Hold;
};

/*
 * Runtime weapon & item catalog bound against the active game DLL via
 * bridge.get_item_id() on q2re, or canonical classic IDs on classic Q2.
 */
class WeaponCatalog {
public:
    WeaponCatalog();

    void Bind(const bot_world_bridge_t &bridge, bool isRerelease);

    const WeaponSpec &Spec(WeaponKind kind) const {
        const size_t idx = static_cast<size_t>(kind);
        return specs_[idx < kWeaponCount ? idx : 0u];
    }

    int32_t WeaponItemId(WeaponKind kind) const {
        const size_t idx = static_cast<size_t>(kind);
        return weaponItemIds_[idx < kWeaponCount ? idx : 0u];
    }

    int32_t AmmoItemId(WeaponKind kind) const {
        const size_t idx = static_cast<size_t>(kind);
        return ammoItemIds_[idx < kWeaponCount ? idx : 0u];
    }

    WeaponKind FromWeaponItemId(int32_t itemId) const;
    WeaponKind FromClassname(const char *classname) const;

    bool HasWeaponAndAmmo(const bot_entity_snapshot_t &botSnap,
                          WeaponKind kind,
                          bool isRerelease,
                          bool infiniteAmmo) const;

    int32_t AmmoCountFor(const bot_entity_snapshot_t &botSnap, WeaponKind kind) const;

    int32_t QuadItemId() const { return quadItemId_; }
    int32_t InvulnItemId() const { return invulnItemId_; }
    int32_t DoubleItemId() const { return doubleItemId_; }
    int32_t PowerShieldItemId() const { return powerShieldItemId_; }

private:
    std::array<WeaponSpec, kWeaponCount> specs_{};
    std::array<int32_t, kWeaponCount> weaponItemIds_{};
    std::array<int32_t, kWeaponCount> ammoItemIds_{};
    int32_t quadItemId_ = 0;
    int32_t invulnItemId_ = 0;
    int32_t doubleItemId_ = 0;
    int32_t powerShieldItemId_ = 0;
};

} // namespace fntech2::bot
