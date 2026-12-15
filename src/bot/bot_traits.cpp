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

#include "bot_traits.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace fntech2::bot {

namespace {

bool EqI(const char *a, const char *b) {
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

/* Single static descriptor table governing every scalar BotTraits field + hard bounds */
constexpr TraitFieldDesc kTraitFields[] = {
    {"fovHalfDeg",           &BotTraits::fovHalfDeg,           35.0f,  90.0f},
    {"reactionTime",         &BotTraits::reactionTime,          0.06f,  0.65f},
    {"peripheralPenalty",    &BotTraits::peripheralPenalty,     0.02f,  0.55f},
    {"hearingRange",         &BotTraits::hearingRange,        256.0f, 1600.0f},
    {"losRefreshHz",         &BotTraits::losRefreshHz,          4.0f,  40.0f},
    {"aimTrackTimeConst",    &BotTraits::aimTrackTimeConst,     0.03f,  0.42f},
    {"leadAccuracy",         &BotTraits::leadAccuracy,          0.10f,  0.98f},
    {"aimNoiseDeg",          &BotTraits::aimNoiseDeg,           0.15f,  7.50f},
    {"turnSpeedDeg",         &BotTraits::turnSpeedDeg,        160.0f, 680.0f},
    {"turnAccelDeg",         &BotTraits::turnAccelDeg,        600.0f, 3600.0f},
    {"turnDamping",          &BotTraits::turnDamping,           4.0f,  22.0f},
    {"handTremorDeg",        &BotTraits::handTremorDeg,         0.04f,  1.60f},
    {"fireConeDeg",          &BotTraits::fireConeDeg,           2.5f,  18.0f},
    {"aimSettleTime",        &BotTraits::aimSettleTime,         0.02f,  0.40f},
    {"recoilKickScale",      &BotTraits::recoilKickScale,       0.15f,  1.60f},
    {"mistakeRateScale",     &BotTraits::mistakeRateScale,      0.02f,  1.50f},
    {"loseTrackChance",      &BotTraits::loseTrackChance,       0.00f,  0.45f},
    {"mistimedShotChance",   &BotTraits::mistimedShotChance,    0.00f,  0.45f},
    {"wrongWeaponChance",    &BotTraits::wrongWeaponChance,     0.00f,  0.40f},
    {"lateDodgeChance",      &BotTraits::lateDodgeChance,       0.00f,  0.55f},
    {"aggression",           &BotTraits::aggression,            0.10f,  0.98f},
    {"combatPreferredRange", &BotTraits::combatPreferredRange, 110.0f, 1100.0f},
    {"strafeBias",           &BotTraits::strafeBias,            0.10f,  1.00f},
    {"strafeFreqHz",         &BotTraits::strafeFreqHz,          0.50f,  3.20f},
    {"jumpBias",             &BotTraits::jumpBias,              0.00f,  0.95f},
    {"strafeJumpSkill",      &BotTraits::strafeJumpSkill,       0.00f,  1.00f},
    {"crouchDodgeBias",      &BotTraits::crouchDodgeBias,       0.00f,  0.80f},
    {"dodgeSkill",           &BotTraits::dodgeSkill,            0.05f,  0.98f},
    {"retreatHealthRatio",   &BotTraits::retreatHealthRatio,    0.10f,  0.68f},
    {"itemFocus",            &BotTraits::itemFocus,             0.15f,  1.00f},
    {"itemTimingSkill",      &BotTraits::itemTimingSkill,       0.00f,  1.00f},
    {"objectiveFocus",       &BotTraits::objectiveFocus,        0.20f,  1.00f},
    {"roamPatience",         &BotTraits::roamPatience,          0.15f,  1.00f},
    {"campTendency",         &BotTraits::campTendency,          0.00f,  0.85f},
    {"chatRate",             &BotTraits::chatRate,              0.00f,  1.00f},
    {"chatDelayScale",       &BotTraits::chatDelayScale,        0.40f,  2.50f},
};

constexpr size_t kTraitFieldCount = sizeof(kTraitFields) / sizeof(kTraitFields[0]);

BotTraits MakeSkillAnchor(int tier) {
    BotTraits t{};
    t.weaponBias.fill(1.0f);

    switch (tier) {
    case 1: /* Novice */
        t.effectiveSkill = 1.0f;
        t.fovHalfDeg = 46.0f;
        t.reactionTime = 0.44f;
        t.peripheralPenalty = 0.40f;
        t.hearingRange = 420.0f;
        t.losRefreshHz = 6.0f;
        t.aimTrackTimeConst = 0.30f;
        t.leadAccuracy = 0.25f;
        t.aimNoiseDeg = 5.4f;
        t.turnSpeedDeg = 200.0f;
        t.turnAccelDeg = 850.0f;
        t.turnDamping = 7.5f;
        t.handTremorDeg = 1.15f;
        t.fireConeDeg = 13.5f;
        t.aimSettleTime = 0.28f;
        t.recoilKickScale = 1.15f;
        t.mistakeRateScale = 1.00f;
        t.loseTrackChance = 0.24f;
        t.mistimedShotChance = 0.25f;
        t.wrongWeaponChance = 0.22f;
        t.lateDodgeChance = 0.36f;
        t.aggression = 0.42f;
        t.combatPreferredRange = 360.0f;
        t.strafeBias = 0.30f;
        t.strafeFreqHz = 0.85f;
        t.jumpBias = 0.12f;
        t.strafeJumpSkill = 0.00f;
        t.crouchDodgeBias = 0.05f;
        t.dodgeSkill = 0.24f;
        t.retreatHealthRatio = 0.24f;
        t.itemFocus = 0.45f;
        t.itemTimingSkill = 0.05f;
        t.objectiveFocus = 0.55f;
        t.roamPatience = 0.45f;
        t.campTendency = 0.10f;
        t.chatRate = 0.35f;
        t.chatDelayScale = 1.25f;
        break;
    case 2: /* Casual */
        t.effectiveSkill = 2.0f;
        t.fovHalfDeg = 54.0f;
        t.reactionTime = 0.33f;
        t.peripheralPenalty = 0.30f;
        t.hearingRange = 560.0f;
        t.losRefreshHz = 9.0f;
        t.aimTrackTimeConst = 0.22f;
        t.leadAccuracy = 0.48f;
        t.aimNoiseDeg = 3.6f;
        t.turnSpeedDeg = 270.0f;
        t.turnAccelDeg = 1200.0f;
        t.turnDamping = 9.0f;
        t.handTremorDeg = 0.72f;
        t.fireConeDeg = 10.0f;
        t.aimSettleTime = 0.20f;
        t.recoilKickScale = 0.90f;
        t.mistakeRateScale = 0.70f;
        t.loseTrackChance = 0.15f;
        t.mistimedShotChance = 0.16f;
        t.wrongWeaponChance = 0.13f;
        t.lateDodgeChance = 0.23f;
        t.aggression = 0.50f;
        t.combatPreferredRange = 360.0f;
        t.strafeBias = 0.50f;
        t.strafeFreqHz = 1.15f;
        t.jumpBias = 0.22f;
        t.strafeJumpSkill = 0.15f;
        t.crouchDodgeBias = 0.12f;
        t.dodgeSkill = 0.46f;
        t.retreatHealthRatio = 0.30f;
        t.itemFocus = 0.58f;
        t.itemTimingSkill = 0.22f;
        t.objectiveFocus = 0.68f;
        t.roamPatience = 0.52f;
        t.campTendency = 0.14f;
        t.chatRate = 0.38f;
        t.chatDelayScale = 1.10f;
        break;
    case 3: /* Veteran */
        t.effectiveSkill = 3.0f;
        t.fovHalfDeg = 62.0f;
        t.reactionTime = 0.24f;
        t.peripheralPenalty = 0.22f;
        t.hearingRange = 760.0f;
        t.losRefreshHz = 14.0f;
        t.aimTrackTimeConst = 0.15f;
        t.leadAccuracy = 0.70f;
        t.aimNoiseDeg = 2.1f;
        t.turnSpeedDeg = 360.0f;
        t.turnAccelDeg = 1700.0f;
        t.turnDamping = 11.0f;
        t.handTremorDeg = 0.42f;
        t.fireConeDeg = 7.2f;
        t.aimSettleTime = 0.13f;
        t.recoilKickScale = 0.68f;
        t.mistakeRateScale = 0.42f;
        t.loseTrackChance = 0.08f;
        t.mistimedShotChance = 0.09f;
        t.wrongWeaponChance = 0.06f;
        t.lateDodgeChance = 0.13f;
        t.aggression = 0.58f;
        t.combatPreferredRange = 360.0f;
        t.strafeBias = 0.68f;
        t.strafeFreqHz = 1.50f;
        t.jumpBias = 0.35f;
        t.strafeJumpSkill = 0.42f;
        t.crouchDodgeBias = 0.20f;
        t.dodgeSkill = 0.66f;
        t.retreatHealthRatio = 0.36f;
        t.itemFocus = 0.70f;
        t.itemTimingSkill = 0.50f;
        t.objectiveFocus = 0.78f;
        t.roamPatience = 0.58f;
        t.campTendency = 0.16f;
        t.chatRate = 0.35f;
        t.chatDelayScale = 0.95f;
        break;
    case 4: /* Hardcore */
        t.effectiveSkill = 4.0f;
        t.fovHalfDeg = 70.0f;
        t.reactionTime = 0.16f;
        t.peripheralPenalty = 0.14f;
        t.hearingRange = 980.0f;
        t.losRefreshHz = 20.0f;
        t.aimTrackTimeConst = 0.09f;
        t.leadAccuracy = 0.86f;
        t.aimNoiseDeg = 1.15f;
        t.turnSpeedDeg = 470.0f;
        t.turnAccelDeg = 2400.0f;
        t.turnDamping = 14.0f;
        t.handTremorDeg = 0.22f;
        t.fireConeDeg = 5.2f;
        t.aimSettleTime = 0.08f;
        t.recoilKickScale = 0.48f;
        t.mistakeRateScale = 0.22f;
        t.loseTrackChance = 0.04f;
        t.mistimedShotChance = 0.04f;
        t.wrongWeaponChance = 0.02f;
        t.lateDodgeChance = 0.06f;
        t.aggression = 0.66f;
        t.combatPreferredRange = 360.0f;
        t.strafeBias = 0.82f;
        t.strafeFreqHz = 1.90f;
        t.jumpBias = 0.50f;
        t.strafeJumpSkill = 0.72f;
        t.crouchDodgeBias = 0.26f;
        t.dodgeSkill = 0.82f;
        t.retreatHealthRatio = 0.40f;
        t.itemFocus = 0.82f;
        t.itemTimingSkill = 0.78f;
        t.objectiveFocus = 0.86f;
        t.roamPatience = 0.64f;
        t.campTendency = 0.18f;
        t.chatRate = 0.30f;
        t.chatDelayScale = 0.80f;
        break;
    default: /* 5: Nightmare */
        t.effectiveSkill = 5.0f;
        t.fovHalfDeg = 78.0f;
        t.reactionTime = 0.10f;
        t.peripheralPenalty = 0.08f;
        t.hearingRange = 1200.0f;
        t.losRefreshHz = 30.0f;
        t.aimTrackTimeConst = 0.05f;
        t.leadAccuracy = 0.95f;
        t.aimNoiseDeg = 0.50f;
        t.turnSpeedDeg = 580.0f;
        t.turnAccelDeg = 3100.0f;
        t.turnDamping = 17.0f;
        t.handTremorDeg = 0.10f;
        t.fireConeDeg = 3.8f;
        t.aimSettleTime = 0.04f;
        t.recoilKickScale = 0.30f;
        t.mistakeRateScale = 0.08f;
        t.loseTrackChance = 0.015f;
        t.mistimedShotChance = 0.015f;
        t.wrongWeaponChance = 0.005f;
        t.lateDodgeChance = 0.02f;
        t.aggression = 0.72f;
        t.combatPreferredRange = 360.0f;
        t.strafeBias = 0.92f;
        t.strafeFreqHz = 2.30f;
        t.jumpBias = 0.65f;
        t.strafeJumpSkill = 0.95f;
        t.crouchDodgeBias = 0.30f;
        t.dodgeSkill = 0.94f;
        t.retreatHealthRatio = 0.44f;
        t.itemFocus = 0.92f;
        t.itemTimingSkill = 0.95f;
        t.objectiveFocus = 0.92f;
        t.roamPatience = 0.72f;
        t.campTendency = 0.16f;
        t.chatRate = 0.25f;
        t.chatDelayScale = 0.70f;
        break;
    }
    return t;
}

TraitModifier MakeMod(const char *field, TraitModOp op, float val) {
    const int32_t idx = FindTraitFieldIndex(field);
    return TraitModifier{static_cast<uint16_t>(idx >= 0 ? idx : 0), op, val};
}

std::vector<std::string> TokenizeLine(const std::string &line) {
    std::vector<std::string> out;
    size_t i = 0;
    const size_t n = line.size();
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(line[i]))) {
            ++i;
        }
        if (i >= n) {
            break;
        }
        if ((line[i] == '/' && i + 1 < n && line[i + 1] == '/') || line[i] == '#') {
            break;
        }
        if (line[i] == '"') {
            ++i;
            std::string tok;
            while (i < n && line[i] != '"') {
                tok.push_back(line[i++]);
            }
            if (i < n && line[i] == '"') {
                ++i;
            }
            out.push_back(tok);
        } else {
            const size_t start = i;
            while (i < n && !std::isspace(static_cast<unsigned char>(line[i])) &&
                   line[i] != '{' && line[i] != '}') {
                ++i;
            }
            if (i == start) {
                out.emplace_back(1, line[i++]);
            } else {
                out.push_back(line.substr(start, i - start));
            }
        }
    }
    return out;
}

} // namespace

int32_t FindTraitFieldIndex(const char *name) {
    if (!name || !name[0]) {
        return -1;
    }
    for (size_t i = 0; i < kTraitFieldCount; ++i) {
        if (EqI(kTraitFields[i].name, name)) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

size_t TraitFieldCount() {
    return kTraitFieldCount;
}

const TraitFieldDesc &GetTraitFieldDesc(size_t index) {
    return kTraitFields[index < kTraitFieldCount ? index : 0u];
}

BotTraits EvaluateSkillCurve(float skill) {
    const float clamped = Clamp(skill, 1.0f, 5.0f);
    const int loTier = ClampInt(static_cast<int>(std::floor(clamped)), 1, 5);
    const int hiTier = ClampInt(loTier + 1, 1, 5);
    const float frac = clamped - static_cast<float>(loTier);

    const BotTraits a = MakeSkillAnchor(loTier);
    if (loTier == hiTier || frac <= 1e-5f) {
        return a;
    }
    const BotTraits b = MakeSkillAnchor(hiTier);

    BotTraits out = a;
    out.effectiveSkill = clamped;
    for (size_t i = 0; i < kTraitFieldCount; ++i) {
        auto mem = kTraitFields[i].member;
        out.*mem = Lerp(a.*mem, b.*mem, frac);
    }
    ClampBotTraits(out);
    return out;
}

void ClampBotTraits(BotTraits &traits) {
    traits.effectiveSkill = Clamp(traits.effectiveSkill, 1.0f, 5.0f);
    for (size_t i = 0; i < kTraitFieldCount; ++i) {
        const TraitFieldDesc &d = kTraitFields[i];
        traits.*(d.member) = Clamp(traits.*(d.member), d.minVal, d.maxVal);
    }
    for (float &b : traits.weaponBias) {
        b = Clamp(b, 0.15f, 2.50f);
    }
}

void ApplyTraitModifiers(BotTraits &traits, const std::vector<TraitModifier> &mods) {
    for (const TraitModifier &m : mods) {
        if (m.fieldIndex >= kTraitFieldCount) {
            continue;
        }
        const TraitFieldDesc &d = kTraitFields[m.fieldIndex];
        float &val = traits.*(d.member);
        switch (m.op) {
        case TraitModOp::Set:
            val = m.value;
            break;
        case TraitModOp::Add:
            val += m.value;
            break;
        case TraitModOp::Scale:
            val *= m.value;
            break;
        }
    }
    ClampBotTraits(traits);
}

TraitDatabase::TraitDatabase() {
    LoadBuiltins();
}

void TraitDatabase::LoadBuiltins() {
    styles_.clear();
    characters_.clear();

    /* Layer 2: 6 orthogonal Play Styles */
    styles_.push_back({
        "rusher",
        {
            MakeMod("aggression", TraitModOp::Add, 0.22f),
            MakeMod("combatPreferredRange", TraitModOp::Set, 190.0f),
            MakeMod("strafeBias", TraitModOp::Scale, 1.15f),
            MakeMod("jumpBias", TraitModOp::Add, 0.18f),
            MakeMod("retreatHealthRatio", TraitModOp::Add, -0.10f),
            MakeMod("itemFocus", TraitModOp::Scale, 0.85f),
            MakeMod("campTendency", TraitModOp::Set, 0.02f),
        }
    });

    styles_.push_back({
        "sniper",
        {
            MakeMod("aggression", TraitModOp::Add, -0.12f),
            MakeMod("combatPreferredRange", TraitModOp::Set, 760.0f),
            MakeMod("aimNoiseDeg", TraitModOp::Scale, 0.78f),
            MakeMod("aimSettleTime", TraitModOp::Add, 0.04f),
            MakeMod("strafeFreqHz", TraitModOp::Scale, 0.80f),
            MakeMod("retreatHealthRatio", TraitModOp::Add, 0.08f),
            MakeMod("campTendency", TraitModOp::Add, 0.26f),
        }
    });

    styles_.push_back({
        "roamer",
        {
            MakeMod("itemFocus", TraitModOp::Add, 0.20f),
            MakeMod("itemTimingSkill", TraitModOp::Add, 0.16f),
            MakeMod("combatPreferredRange", TraitModOp::Set, 380.0f),
            MakeMod("roamPatience", TraitModOp::Add, 0.18f),
            MakeMod("strafeJumpSkill", TraitModOp::Add, 0.14f),
            MakeMod("campTendency", TraitModOp::Set, 0.04f),
        }
    });

    styles_.push_back({
        "hunter",
        {
            MakeMod("aggression", TraitModOp::Add, 0.16f),
            MakeMod("hearingRange", TraitModOp::Scale, 1.20f),
            MakeMod("combatPreferredRange", TraitModOp::Set, 310.0f),
            MakeMod("objectiveFocus", TraitModOp::Add, 0.10f),
            MakeMod("roamPatience", TraitModOp::Add, 0.12f),
        }
    });

    styles_.push_back({
        "ambusher",
        {
            MakeMod("aggression", TraitModOp::Add, -0.06f),
            MakeMod("combatPreferredRange", TraitModOp::Set, 290.0f),
            MakeMod("hearingRange", TraitModOp::Scale, 1.25f),
            MakeMod("campTendency", TraitModOp::Add, 0.34f),
            MakeMod("crouchDodgeBias", TraitModOp::Add, 0.16f),
            MakeMod("itemFocus", TraitModOp::Add, 0.10f),
        }
    });

    styles_.push_back({
        "skirmisher",
        {
            MakeMod("combatPreferredRange", TraitModOp::Set, 410.0f),
            MakeMod("strafeBias", TraitModOp::Add, 0.16f),
            MakeMod("strafeFreqHz", TraitModOp::Scale, 1.20f),
            MakeMod("dodgeSkill", TraitModOp::Add, 0.12f),
            MakeMod("retreatHealthRatio", TraitModOp::Add, 0.06f),
            MakeMod("itemFocus", TraitModOp::Add, 0.08f),
        }
    });

    /* Layer 3: 16 standalone clean-room built-in characters using standard baseq2 skins */
    auto addChar = [&](const char *name, const char *skin, const char *style,
                       const char *chatBank, float minSk, float maxSk,
                       std::vector<TraitModifier> mods,
                       std::vector<WeaponBiasOverride> wbias) {
        BotCharacterDef c{};
        c.name = name;
        c.skin = skin;
        c.styleName = style;
        c.chatBank = chatBank;
        c.minSkill = minSk;
        c.maxSkill = maxSk;
        c.modifiers = std::move(mods);
        c.weaponBiases = std::move(wbias);
        characters_.push_back(std::move(c));
    };

    addChar("Vanguard", "male/grunt", "rusher", "tactical", 1.5f, 5.0f,
            {MakeMod("aggression", TraitModOp::Add, 0.08f)},
            {{WeaponKind::RocketLauncher, 1.35f}, {WeaponKind::SuperShotgun, 1.25f}});

    addChar("Kestrel", "female/athena", "sniper", "stoic", 2.0f, 5.0f,
            {MakeMod("aimNoiseDeg", TraitModOp::Scale, 0.88f)},
            {{WeaponKind::Railgun, 1.55f}, {WeaponKind::Machinegun, 1.15f}});

    addChar("Cobalt", "cyborg/oni911", "roamer", "tactical", 2.0f, 5.0f,
            {MakeMod("itemTimingSkill", TraitModOp::Add, 0.12f)},
            {{WeaponKind::RocketLauncher, 1.25f}, {WeaponKind::HyperBlaster, 1.25f}});

    addChar("Brimstone", "male/major", "hunter", "cocky", 1.5f, 5.0f,
            {MakeMod("aggression", TraitModOp::Add, 0.10f), MakeMod("chatRate", TraitModOp::Add, 0.15f)},
            {{WeaponKind::Chaingun, 1.35f}, {WeaponKind::RocketLauncher, 1.20f}});

    addChar("Vesper", "female/voodoo", "skirmisher", "playful", 1.5f, 5.0f,
            {MakeMod("strafeFreqHz", TraitModOp::Scale, 1.12f)},
            {{WeaponKind::HyperBlaster, 1.35f}, {WeaponKind::SuperShotgun, 1.20f}});

    addChar("Bulwark", "male/flak", "ambusher", "stoic", 1.0f, 4.5f,
            {MakeMod("retreatHealthRatio", TraitModOp::Add, -0.06f)},
            {{WeaponKind::GrenadeLauncher, 1.40f}, {WeaponKind::SuperShotgun, 1.30f}});

    addChar("Helios", "cyborg/ps9000", "sniper", "tactical", 2.5f, 5.0f,
            {MakeMod("leadAccuracy", TraitModOp::Add, 0.06f)},
            {{WeaponKind::Railgun, 1.45f}, {WeaponKind::HyperBlaster, 1.25f}});

    addChar("Riptide", "female/cobalt", "rusher", "cocky", 1.5f, 5.0f,
            {MakeMod("jumpBias", TraitModOp::Add, 0.12f)},
            {{WeaponKind::SuperShotgun, 1.45f}, {WeaponKind::Chaingun, 1.20f}});

    addChar("Marrow", "male/howitzer", "hunter", "stoic", 1.0f, 4.5f,
            {MakeMod("objectiveFocus", TraitModOp::Add, 0.12f)},
            {{WeaponKind::RocketLauncher, 1.40f}, {WeaponKind::GrenadeLauncher, 1.25f}});

    addChar("Sable", "female/lotus", "ambusher", "playful", 1.5f, 5.0f,
            {MakeMod("hearingRange", TraitModOp::Scale, 1.15f)},
            {{WeaponKind::Railgun, 1.30f}, {WeaponKind::SuperShotgun, 1.25f}});

    addChar("Tarmac", "male/cipher", "roamer", "tactical", 1.0f, 5.0f,
            {MakeMod("itemFocus", TraitModOp::Add, 0.10f)},
            {{WeaponKind::Chaingun, 1.30f}, {WeaponKind::Shotgun, 1.15f}});

    addChar("Quasar", "cyborg/tyr574", "skirmisher", "cocky", 2.5f, 5.0f,
            {MakeMod("dodgeSkill", TraitModOp::Add, 0.08f)},
            {{WeaponKind::RocketLauncher, 1.30f}, {WeaponKind::Railgun, 1.30f}});

    addChar("Javelin", "female/brianna", "hunter", "tactical", 1.5f, 5.0f,
            {MakeMod("turnSpeedDeg", TraitModOp::Scale, 1.08f)},
            {{WeaponKind::Machinegun, 1.25f}, {WeaponKind::Railgun, 1.30f}});

    addChar("Cinder", "male/razor", "rusher", "playful", 1.0f, 4.5f,
            {MakeMod("strafeBias", TraitModOp::Add, 0.10f)},
            {{WeaponKind::HyperBlaster, 1.35f}, {WeaponKind::RocketLauncher, 1.25f}});

    addChar("Warden", "male/viper", "ambusher", "tactical", 2.0f, 5.0f,
            {MakeMod("objectiveFocus", TraitModOp::Add, 0.15f)},
            {{WeaponKind::Chaingun, 1.30f}, {WeaponKind::Railgun, 1.20f}});

    addChar("Echo", "female/venus", "roamer", "playful", 1.0f, 5.0f,
            {MakeMod("strafeJumpSkill", TraitModOp::Add, 0.12f)},
            {{WeaponKind::RocketLauncher, 1.25f}, {WeaponKind::SuperShotgun, 1.25f}});
}

bool TraitDatabase::ParseStyleText(const std::string &text) {
    PlayStyleDef cur{};
    bool inBlock = false;
    bool parsedAny = false;

    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) {
            eol = text.size();
        }
        const std::vector<std::string> toks = TokenizeLine(text.substr(pos, eol - pos));
        pos = eol + 1;
        if (toks.empty()) {
            continue;
        }
        if (!inBlock) {
            if (EqI(toks[0].c_str(), "style") && toks.size() >= 2) {
                cur = {};
                cur.name = toks[1];
                inBlock = true;
            }
        } else {
            if (toks[0] == "}") {
                if (!cur.name.empty()) {
                    auto it = std::find_if(styles_.begin(), styles_.end(),
                                           [&](const PlayStyleDef &d) { return EqI(d.name.c_str(), cur.name.c_str()); });
                    if (it != styles_.end()) {
                        *it = std::move(cur);
                    } else {
                        styles_.push_back(std::move(cur));
                    }
                    parsedAny = true;
                }
                inBlock = false;
            } else if (toks[0] == "{") {
                continue;
            } else if (toks.size() >= 3) {
                TraitModOp op = TraitModOp::Set;
                if (EqI(toks[0].c_str(), "set")) {
                    op = TraitModOp::Set;
                } else if (EqI(toks[0].c_str(), "add")) {
                    op = TraitModOp::Add;
                } else if (EqI(toks[0].c_str(), "scale")) {
                    op = TraitModOp::Scale;
                } else {
                    continue;
                }
                const int32_t fi = FindTraitFieldIndex(toks[1].c_str());
                if (fi >= 0) {
                    cur.modifiers.push_back({static_cast<uint16_t>(fi), op,
                                             static_cast<float>(std::atof(toks[2].c_str()))});
                }
            }
        }
    }
    return parsedAny;
}

bool TraitDatabase::ParseCharacterText(const std::string &text, const WeaponCatalog &weapons) {
    BotCharacterDef cur{};
    bool inBlock = false;
    bool parsedAny = false;

    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) {
            eol = text.size();
        }
        const std::vector<std::string> toks = TokenizeLine(text.substr(pos, eol - pos));
        pos = eol + 1;
        if (toks.empty()) {
            continue;
        }
        if (!inBlock) {
            if (EqI(toks[0].c_str(), "bot") && toks.size() >= 2) {
                cur = {};
                cur.name = toks[1];
                cur.skin = "male/grunt";
                cur.styleName = "skirmisher";
                cur.chatBank = "tactical";
                inBlock = true;
            }
        } else {
            if (toks[0] == "}") {
                if (!cur.name.empty()) {
                    auto it = std::find_if(characters_.begin(), characters_.end(),
                                           [&](const BotCharacterDef &d) { return EqI(d.name.c_str(), cur.name.c_str()); });
                    if (it != characters_.end()) {
                        *it = std::move(cur);
                    } else {
                        characters_.push_back(std::move(cur));
                    }
                    parsedAny = true;
                }
                inBlock = false;
            } else if (toks[0] == "{") {
                continue;
            } else if (EqI(toks[0].c_str(), "skin") && toks.size() >= 2) {
                cur.skin = toks[1];
            } else if (EqI(toks[0].c_str(), "style") && toks.size() >= 2) {
                cur.styleName = toks[1];
            } else if (EqI(toks[0].c_str(), "chat") && toks.size() >= 2) {
                cur.chatBank = toks[1];
            } else if (EqI(toks[0].c_str(), "skill_band") && toks.size() >= 3) {
                cur.minSkill = Clamp(static_cast<float>(std::atof(toks[1].c_str())), 1.0f, 5.0f);
                cur.maxSkill = Clamp(static_cast<float>(std::atof(toks[2].c_str())), cur.minSkill, 5.0f);
            } else if (EqI(toks[0].c_str(), "weapon_bias") && toks.size() >= 3) {
                const WeaponKind wk = weapons.FromClassname(toks[1].c_str());
                if (wk != WeaponKind::None) {
                    cur.weaponBiases.push_back({wk, static_cast<float>(std::atof(toks[2].c_str()))});
                }
            } else if (toks.size() >= 3) {
                TraitModOp op = TraitModOp::Set;
                if (EqI(toks[0].c_str(), "set")) {
                    op = TraitModOp::Set;
                } else if (EqI(toks[0].c_str(), "add")) {
                    op = TraitModOp::Add;
                } else if (EqI(toks[0].c_str(), "scale")) {
                    op = TraitModOp::Scale;
                } else {
                    continue;
                }
                const int32_t fi = FindTraitFieldIndex(toks[1].c_str());
                if (fi >= 0) {
                    cur.modifiers.push_back({static_cast<uint16_t>(fi), op,
                                             static_cast<float>(std::atof(toks[2].c_str()))});
                }
            }
        }
    }
    return parsedAny;
}

bool TraitDatabase::ParseQ2ReCharactersText(const std::string &text) {
    /* Optional clean-room parser for user-supplied q2re bots/characters.txt key/value entries */
    static const char *const kStyleCycle[] = {
        "rusher", "sniper", "roamer", "hunter", "ambusher", "skirmisher"
    };
    static const char *const kChatCycle[] = {
        "tactical", "cocky", "stoic", "playful"
    };

    size_t added = 0;
    std::string curName;
    std::string curSkin;
    bool inObj = false;

    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) {
            eol = text.size();
        }
        const std::vector<std::string> toks = TokenizeLine(text.substr(pos, eol - pos));
        pos = eol + 1;
        if (toks.empty()) {
            continue;
        }
        for (size_t i = 0; i < toks.size(); ++i) {
            if (toks[i] == "{") {
                inObj = true;
                curName.clear();
                curSkin.clear();
            } else if (toks[i] == "}") {
                if (inObj && !curName.empty() && !curSkin.empty()) {
                    if (!FindCharacter(curName.c_str())) {
                        BotCharacterDef c{};
                        c.name = curName;
                        c.skin = curSkin;
                        c.styleName = kStyleCycle[added % 6u];
                        c.chatBank = kChatCycle[added % 4u];
                        characters_.push_back(std::move(c));
                        ++added;
                    }
                }
                inObj = false;
            }
        }
        if (inObj && toks.size() >= 2) {
            if (EqI(toks[0].c_str(), "name")) {
                curName = toks[1];
            } else if (EqI(toks[0].c_str(), "skin") || EqI(toks[0].c_str(), "model")) {
                curSkin = toks[1];
            }
        }
    }
    return added > 0;
}

void TraitDatabase::LoadOptionalFromFs(const bot_world_bridge_t &bridge, const WeaponCatalog &weapons) {
    if (!bridge.read_fs_file || !bridge.free_fs_file) {
        return;
    }
    auto tryRead = [&](const char *vpath) -> std::string {
        size_t sz = 0;
        void *buf = bridge.read_fs_file(bridge.user_data, vpath, &sz);
        if (!buf) {
            return {};
        }
        std::string s;
        if (sz > 0) {
            s.assign(static_cast<const char *>(buf), sz);
        }
        bridge.free_fs_file(bridge.user_data, buf);
        return s;
    };

    const std::string styleTxt = tryRead("bots/fntech2.style");
    if (!styleTxt.empty()) {
        ParseStyleText(styleTxt);
    }
    const std::string botTxt = tryRead("bots/fntech2.bot");
    if (!botTxt.empty()) {
        ParseCharacterText(botTxt, weapons);
    }
    const std::string q2reChars = tryRead("bots/characters.txt");
    if (!q2reChars.empty()) {
        ParseQ2ReCharactersText(q2reChars);
    }
}

const PlayStyleDef *TraitDatabase::FindStyle(const char *name) const {
    if (!name || !name[0]) {
        return nullptr;
    }
    for (const PlayStyleDef &s : styles_) {
        if (EqI(s.name.c_str(), name)) {
            return &s;
        }
    }
    return nullptr;
}

const BotCharacterDef *TraitDatabase::FindCharacter(const char *name) const {
    if (!name || !name[0]) {
        return nullptr;
    }
    for (const BotCharacterDef &c : characters_) {
        if (EqI(c.name.c_str(), name)) {
            return &c;
        }
    }
    return nullptr;
}

const BotCharacterDef &TraitDatabase::PickNextCharacter(const std::vector<std::string> &usedNames,
                                                        FastRng &rng) const {
    std::vector<size_t> unused;
    unused.reserve(characters_.size());
    for (size_t i = 0; i < characters_.size(); ++i) {
        bool used = false;
        for (const std::string &u : usedNames) {
            if (EqI(u.c_str(), characters_[i].name.c_str())) {
                used = true;
                break;
            }
        }
        if (!used) {
            unused.push_back(i);
        }
    }
    if (!unused.empty()) {
        return characters_[unused[rng.Uniform(static_cast<uint32_t>(unused.size()))]];
    }
    return characters_[rng.Uniform(static_cast<uint32_t>(characters_.size()))];
}

BotTraits TraitDatabase::ResolveTraits(float baseSkill,
                                       float skillVariance,
                                       const BotCharacterDef *character,
                                       const char *styleOverride,
                                       FastRng &rng) const {
    /* Layer 1: Continuous skill curve with variance cleanly reflected off [1, 5] bounds */
    const float rawSkill = baseSkill + rng.NextSigned() * std::max(0.0f, skillVariance);
    float effSkill = ReflectInRange(rawSkill, 1.0f, 5.0f);
    if (character) {
        effSkill = ReflectInRange(effSkill, character->minSkill, character->maxSkill);
    }

    BotTraits traits = EvaluateSkillCurve(effSkill);

    /* Layer 2: Play Style modifiers */
    const char *styleKey = (styleOverride && styleOverride[0])
                               ? styleOverride
                               : (character ? character->styleName.c_str() : "skirmisher");
    if (const PlayStyleDef *style = FindStyle(styleKey)) {
        ApplyTraitModifiers(traits, style->modifiers);
    }

    /* Layer 3: Character sparse trait modifiers + per-weapon biases */
    if (character) {
        ApplyTraitModifiers(traits, character->modifiers);
        for (const WeaponBiasOverride &wb : character->weaponBiases) {
            const size_t wi = static_cast<size_t>(wb.weapon);
            if (wi > 0 && wi < kWeaponCount) {
                traits.weaponBias[wi] = wb.bias;
            }
        }
    }

    ClampBotTraits(traits);
    return traits;
}

} // namespace fntech2::bot
