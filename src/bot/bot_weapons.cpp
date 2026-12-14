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

#include "bot_weapons.hpp"

#include <cctype>
#include <cstring>

namespace fntech2::bot {

namespace {

bool EqualsIgnoreCase(const char *a, const char *b) {
    if (!a || !b) {
        return false;
    }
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

} // namespace

WeaponCatalog::WeaponCatalog() {
    auto set = [&](WeaponSpec s) {
        specs_[static_cast<size_t>(s.kind)] = s;
    };

    set({WeaponKind::None, "", "", "none",
         0, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
         false, false, false, false, false, TriggerCadence::Hold});

    set({WeaponKind::Blaster, "weapon_blaster", "", "blaster",
         0, 0.45f, 1000.0f, 0.0f, 2.0f, 15.0f, 0.0f, 0.0f, 0.0f, 700.0f, 0.35f,
         false, false, false, false, false, TriggerCadence::Hold});

    set({WeaponKind::Shotgun, "weapon_shotgun", "ammo_shells", "shotgun",
         1, 1.0f, 0.0f, 0.0f, 0.0f, 48.0f, 0.0f, 0.0f, 40.0f, 420.0f, 0.65f,
         true, false, false, false, false, TriggerCadence::TapWhenSettled});

    set({WeaponKind::SuperShotgun, "weapon_supershotgun", "ammo_shells", "ssg",
         2, 1.1f, 0.0f, 0.0f, 0.0f, 120.0f, 0.0f, 0.0f, 0.0f, 280.0f, 1.15f,
         true, false, false, false, false, TriggerCadence::TapWhenSettled});

    set({WeaponKind::Machinegun, "weapon_machinegun", "ammo_bullets", "mg",
         1, 0.10f, 0.0f, 0.0f, 0.0f, 8.0f, 0.0f, 0.0f, 80.0f, 950.0f, 0.78f,
         true, false, false, false, false, TriggerCadence::Burst});

    set({WeaponKind::Chaingun, "weapon_chaingun", "ammo_bullets", "cg",
         1, 0.05f, 0.0f, 0.0f, 0.0f, 6.0f, 0.0f, 0.0f, 80.0f, 850.0f, 1.25f,
         true, false, false, false, false, TriggerCadence::Burst});

    set({WeaponKind::HandGrenade, "ammo_grenades", "ammo_grenades", "hg",
         1, 1.25f, 600.0f, 800.0f, 4.0f, 120.0f, 160.0f, 60.0f, 140.0f, 520.0f, 0.55f,
         false, false, true, false, false, TriggerCadence::TapWhenSettled});

    set({WeaponKind::GrenadeLauncher, "weapon_grenadelauncher", "ammo_grenades", "gl",
         1, 1.1f, 600.0f, 800.0f, 4.0f, 120.0f, 160.0f, 60.0f, 170.0f, 560.0f, 0.90f,
         false, false, true, false, false, TriggerCadence::TapWhenSettled});

    set({WeaponKind::RocketLauncher, "weapon_rocketlauncher", "ammo_rockets", "rl",
         1, 0.80f, 650.0f, 0.0f, 4.0f, 110.0f, 120.0f, 60.0f, 160.0f, 900.0f, 1.35f,
         false, false, true, false, false, TriggerCadence::TapWhenSettled});

    set({WeaponKind::HyperBlaster, "weapon_hyperblaster", "ammo_cells", "hb",
         1, 0.10f, 1000.0f, 0.0f, 2.0f, 15.0f, 0.0f, 0.0f, 60.0f, 760.0f, 1.15f,
         false, false, false, false, false, TriggerCadence::Burst});

    set({WeaponKind::Railgun, "weapon_railgun", "ammo_slugs", "rg",
         1, 1.50f, 0.0f, 0.0f, 0.0f, 100.0f, 0.0f, 0.0f, 240.0f, 2400.0f, 1.45f,
         true, true, false, false, false, TriggerCadence::TapWhenSettled});

    set({WeaponKind::Bfg10k, "weapon_bfg", "ammo_cells", "bfg",
         50, 2.20f, 400.0f, 0.0f, 8.0f, 200.0f, 360.0f, 90.0f, 260.0f, 1400.0f, 1.65f,
         false, false, true, false, false, TriggerCadence::TapWhenSettled});

    set({WeaponKind::Chainfist, "weapon_chainfist", "", "chainfist",
         0, 0.15f, 0.0f, 0.0f, 0.0f, 15.0f, 0.0f, 0.0f, 0.0f, 72.0f, 0.45f,
         true, false, false, true, false, TriggerCadence::Hold});

    set({WeaponKind::IonRipper, "weapon_ionripper", "ammo_cells", "ionripper",
         2, 0.20f, 500.0f, 0.0f, 3.0f, 30.0f, 0.0f, 0.0f, 80.0f, 680.0f, 0.95f,
         false, false, false, false, false, TriggerCadence::Burst});

    set({WeaponKind::Phalanx, "weapon_phalanx", "ammo_magslug", "phalanx",
         1, 1.0f, 725.0f, 0.0f, 4.0f, 140.0f, 120.0f, 60.0f, 170.0f, 880.0f, 1.32f,
         false, false, true, false, false, TriggerCadence::TapWhenSettled});

    set({WeaponKind::EtfRifle, "weapon_etf_rifle", "ammo_flechettes", "etf",
         1, 0.10f, 1150.0f, 0.0f, 2.0f, 10.0f, 0.0f, 0.0f, 70.0f, 820.0f, 1.05f,
         false, false, false, false, false, TriggerCadence::Burst});

    set({WeaponKind::ProxLauncher, "weapon_proxlauncher", "ammo_prox", "prox",
         1, 1.1f, 600.0f, 800.0f, 4.0f, 90.0f, 180.0f, 55.0f, 180.0f, 550.0f, 0.85f,
         false, false, true, false, false, TriggerCadence::TapWhenSettled});

    /* Rogue Plasma Beam & Disruptor: electric/energy underwater discharge guard */
    set({WeaponKind::PlasmaBeam, "weapon_plasmabeam", "ammo_cells", "plasmabeam",
         1, 0.10f, 0.0f, 0.0f, 0.0f, 15.0f, 0.0f, 0.0f, 40.0f, 650.0f, 1.30f,
         true, false, false, false, true, TriggerCadence::Hold});

    set({WeaponKind::Disruptor, "weapon_disintegrator", "ammo_disruptor", "disruptor",
         1, 1.4f, 1000.0f, 0.0f, 6.0f, 150.0f, 120.0f, 50.0f, 180.0f, 1100.0f, 1.40f,
         false, false, true, false, true, TriggerCadence::TapWhenSettled});

    /* Default canonical IDs for unit tests / classic Q2 */
    for (size_t i = 0; i < kWeaponCount; ++i) {
        weaponItemIds_[i] = static_cast<int32_t>(i);
        ammoItemIds_[i] = 0;
    }
}

void WeaponCatalog::Bind(const bot_world_bridge_t &bridge, bool isRerelease) {
    weaponItemIds_.fill(0);
    ammoItemIds_.fill(0);
    quadItemId_ = 0;
    invulnItemId_ = 0;
    doubleItemId_ = 0;
    powerShieldItemId_ = 0;

    if (isRerelease && bridge.get_item_id) {
        for (size_t i = 1; i < kWeaponCount; ++i) {
            const WeaponSpec &s = specs_[i];
            if (s.classname && s.classname[0]) {
                weaponItemIds_[i] = bridge.get_item_id(bridge.user_data, s.classname);
            }
            if (s.ammoClassname && s.ammoClassname[0]) {
                ammoItemIds_[i] = bridge.get_item_id(bridge.user_data, s.ammoClassname);
            }
        }
        quadItemId_ = bridge.get_item_id(bridge.user_data, "item_quad");
        invulnItemId_ = bridge.get_item_id(bridge.user_data, "item_invulnerability");
        doubleItemId_ = bridge.get_item_id(bridge.user_data, "item_double");
        powerShieldItemId_ = bridge.get_item_id(bridge.user_data, "item_power_shield");
    } else {
        /* Classic Q2 canonical IDs matching bot_bridge.c */
        for (size_t i = 1; i < kWeaponCount; ++i) {
            weaponItemIds_[i] = static_cast<int32_t>(i);
        }
    }
}

WeaponKind WeaponCatalog::FromWeaponItemId(int32_t itemId) const {
    if (itemId <= 0) {
        return WeaponKind::None;
    }
    for (size_t i = 1; i < kWeaponCount; ++i) {
        if (weaponItemIds_[i] == itemId) {
            return static_cast<WeaponKind>(i);
        }
    }
    return WeaponKind::None;
}

WeaponKind WeaponCatalog::FromClassname(const char *classname) const {
    if (!classname || !classname[0]) {
        return WeaponKind::None;
    }
    for (size_t i = 1; i < kWeaponCount; ++i) {
        if (EqualsIgnoreCase(specs_[i].classname, classname) ||
            EqualsIgnoreCase(specs_[i].shortName, classname)) {
            return static_cast<WeaponKind>(i);
        }
    }
    return WeaponKind::None;
}

int32_t WeaponCatalog::AmmoCountFor(const bot_entity_snapshot_t &botSnap, WeaponKind kind) const {
    const size_t idx = static_cast<size_t>(kind);
    if (idx == 0 || idx >= kWeaponCount) {
        return 0;
    }
    const WeaponSpec &spec = specs_[idx];
    if (spec.ammoPerShot <= 0) {
        return 999;
    }
    const int32_t ammoId = ammoItemIds_[idx];
    if (botSnap.inventory && ammoId > 0 && ammoId < BOT_MAX_ITEMS) {
        return botSnap.inventory[ammoId];
    }
    if (FromWeaponItemId(botSnap.weapon) == kind) {
        return botSnap.ammo_current;
    }
    return 0;
}

bool WeaponCatalog::HasWeaponAndAmmo(const bot_entity_snapshot_t &botSnap,
                                     WeaponKind kind,
                                     bool isRerelease,
                                     bool infiniteAmmo) const {
    const size_t idx = static_cast<size_t>(kind);
    if (idx == 0 || idx >= kWeaponCount) {
        return false;
    }
    const WeaponSpec &spec = specs_[idx];
    const int32_t wid = weaponItemIds_[idx];
    if (wid <= 0) {
        return false;
    }

    if (isRerelease && botSnap.inventory) {
        if (wid >= BOT_MAX_ITEMS || botSnap.inventory[wid] <= 0) {
            return false;
        }
        if (spec.ammoPerShot <= 0 || infiniteAmmo) {
            return true;
        }
        const int32_t aid = ammoItemIds_[idx];
        if (aid <= 0 || aid >= BOT_MAX_ITEMS) {
            return false;
        }
        return botSnap.inventory[aid] >= spec.ammoPerShot;
    }

    /* Classic Q2 fallback: current weapon always usable if ammo_current suffices;
     * blaster always available; per-life owned weapons tracked in classic_weapon_mask. */
    if (kind == WeaponKind::Blaster) {
        return true;
    }
    if (FromWeaponItemId(botSnap.weapon) == kind) {
        return spec.ammoPerShot <= 0 || infiniteAmmo || botSnap.ammo_current >= spec.ammoPerShot;
    }
    if (!isRerelease && idx < 32 && (botSnap.classic_weapon_mask & (1u << idx)) != 0u) {
        return true;
    }
    return false;
}

} // namespace fntech2::bot
