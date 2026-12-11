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

#include "bot_math.hpp"
#include "bot_weapons.hpp"
#include "server/bot_api.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace fntech2::bot {

/*
 * Single flat, cache-hot POD BotTraits struct embedded directly on each BotAgent.
 * Resolved ONCE per spawn across three orthogonal layers:
 *   1. Skill Curve (1.0 .. 5.0) with continuous fractional interpolation & reflected variance
 *   2. Play Style (.style) — combat range, aggression, strafe rhythm, item focus, patience
 *   3. Character (.bot) — name, skin, skill band, sparse set/add/scale modifiers via one
 *      static field-descriptor table with hard [min, max] clamps, plus per-weapon biases.
 *
 * Zero per-frame string lookups, zero parallel sidecar arrays.
 */
struct BotTraits {
    /* Resolved skill level [1.0, 5.0] */
    float effectiveSkill = 3.0f;

    /* Perception & reaction */
    float fovHalfDeg = 60.0f;
    float reactionTime = 0.26f;
    float peripheralPenalty = 0.24f;
    float hearingRange = 720.0f;
    float losRefreshHz = 12.0f;

    /* Human aim physics */
    float aimTrackTimeConst = 0.16f;
    float leadAccuracy = 0.65f;
    float aimNoiseDeg = 2.4f;
    float turnSpeedDeg = 320.0f;
    float turnAccelDeg = 1400.0f;
    float turnDamping = 10.0f;
    float handTremorDeg = 0.45f;
    float fireConeDeg = 7.5f;
    float aimSettleTime = 0.14f;
    float recoilKickScale = 0.7f;

    /* Under-pressure human mistake probabilities */
    float mistakeRateScale = 0.50f;
    float loseTrackChance = 0.10f;
    float mistimedShotChance = 0.10f;
    float wrongWeaponChance = 0.08f;
    float lateDodgeChance = 0.14f;

    /* Combat, movement, items & tactics */
    float aggression = 0.55f;
    float combatPreferredRange = 360.0f;
    float strafeBias = 0.65f;
    float strafeFreqHz = 1.4f;
    float jumpBias = 0.30f;
    float strafeJumpSkill = 0.35f;
    float crouchDodgeBias = 0.20f;
    float dodgeSkill = 0.60f;
    float retreatHealthRatio = 0.34f;
    float itemFocus = 0.65f;
    float itemTimingSkill = 0.45f;
    float objectiveFocus = 0.75f;
    float roamPatience = 0.55f;
    float campTendency = 0.15f;

    /* Chat temperament */
    float chatRate = 0.35f;
    float chatDelayScale = 1.0f;

    /* Per-weapon preference multipliers (1.0 = neutral) */
    std::array<float, kWeaponCount> weaponBias{};
};

enum class TraitModOp : uint8_t {
    Set = 0,
    Add,
    Scale
};

struct TraitModifier {
    uint16_t    fieldIndex = 0;
    TraitModOp  op = TraitModOp::Set;
    float       value = 0.0f;
};

struct WeaponBiasOverride {
    WeaponKind  weapon = WeaponKind::None;
    float       bias = 1.0f;
};

struct PlayStyleDef {
    std::string                 name;
    std::vector<TraitModifier>  modifiers;
};

struct BotCharacterDef {
    std::string                     name;
    std::string                     skin;
    std::string                     styleName;
    std::string                     chatBank;
    float                           minSkill = 1.0f;
    float                           maxSkill = 5.0f;
    std::vector<TraitModifier>      modifiers;
    std::vector<WeaponBiasOverride> weaponBiases;
};

/* Static field descriptor metadata for clean-room trait parsing & clamping */
struct TraitFieldDesc {
    const char *name;
    float BotTraits::*member;
    float minVal;
    float maxVal;
};

/* Lookup trait field index by name (-1 if unknown) */
int32_t FindTraitFieldIndex(const char *name);
size_t TraitFieldCount();
const TraitFieldDesc &GetTraitFieldDesc(size_t index);

/* Evaluate Layer 1 continuous skill curve at fractional skill in [1.0, 5.0] */
BotTraits EvaluateSkillCurve(float skill);

/* Clamp every trait field strictly to its descriptor's [minVal, maxVal] */
void ClampBotTraits(BotTraits &traits);

/* Apply a list of sparse set/add/scale modifiers and clamp */
void ApplyTraitModifiers(BotTraits &traits, const std::vector<TraitModifier> &mods);

/* Clean-room built-in + optional filesystem-loaded play styles and character roster */
class TraitDatabase {
public:
    TraitDatabase();

    void LoadBuiltins();

    /* Optionally parses clean-room .style / .bot text or user-supplied q2re bots/characters.txt */
    void LoadOptionalFromFs(const bot_world_bridge_t &bridge, const WeaponCatalog &weapons);
    bool ParseStyleText(const std::string &text);
    bool ParseCharacterText(const std::string &text, const WeaponCatalog &weapons);
    bool ParseQ2ReCharactersText(const std::string &text);

    const PlayStyleDef *FindStyle(const char *name) const;
    const BotCharacterDef *FindCharacter(const char *name) const;
    const BotCharacterDef &PickNextCharacter(const std::vector<std::string> &usedNames, FastRng &rng) const;

    /* Resolve all 3 layers once at spawn into flat POD BotTraits */
    BotTraits ResolveTraits(float baseSkill,
                            float skillVariance,
                            const BotCharacterDef *character,
                            const char *styleOverride,
                            FastRng &rng) const;

    const std::vector<PlayStyleDef> &Styles() const { return styles_; }
    const std::vector<BotCharacterDef> &Characters() const { return characters_; }

private:
    std::vector<PlayStyleDef> styles_;
    std::vector<BotCharacterDef> characters_;
};

} // namespace fntech2::bot
