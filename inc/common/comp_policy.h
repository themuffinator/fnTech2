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
*/

#ifndef COMMON_COMP_POLICY_H
#define COMMON_COMP_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    COMP_RULESET_OPEN = 0,
    COMP_RULESET_STANDARD = 1,
    COMP_RULESET_STRICT = 2,
    COMP_RULESET_CUSTOM = 3
} comp_ruleset_t;

typedef enum {
    COMP_ALLOW_ENEMY_OUTLINE   = 1u << 0,
    COMP_ALLOW_ENEMY_RIMLIGHT  = 1u << 1,
    COMP_ALLOW_TEAM_XRAY       = 1u << 2,
    COMP_ALLOW_SIMPLE_PICKUPS  = 1u << 3,
    COMP_ALLOW_COLORED_PICKUPS = 1u << 4,
    COMP_ALLOW_VWEP_SHADING    = 1u << 5,
    COMP_ALLOW_BRIGHTSKINS     = 1u << 6,
    COMP_ALLOW_FORCED_SKINS    = 1u << 7,
    COMP_ALLOW_DRAWFLAT        = 1u << 8,
    COMP_ALLOW_LATE_LOOK       = 1u << 9,
    COMP_ALLOW_ALL             = (1u << 10) - 1u
} comp_policy_flag_t;

#define COMP_RULESET_STANDARD_MASK \
    (COMP_ALLOW_ENEMY_RIMLIGHT | COMP_ALLOW_SIMPLE_PICKUPS | \
     COMP_ALLOW_COLORED_PICKUPS | COMP_ALLOW_VWEP_SHADING | \
     COMP_ALLOW_BRIGHTSKINS | COMP_ALLOW_FORCED_SKINS | \
     COMP_ALLOW_LATE_LOOK)

#define COMP_RULESET_STRICT_MASK \
    (COMP_ALLOW_FORCED_SKINS | COMP_ALLOW_LATE_LOOK)

typedef struct {
    comp_ruleset_t ruleset;
    uint32_t       allowed_mask;
    bool           enforced; /* true when active live server advertised a rule */
} comp_policy_state_t;

/* Pure helpers (no engine dependency; unit-testable). */
comp_ruleset_t CompPolicy_ParseRulesetName(const char *name);
const char *CompPolicy_RulesetName(comp_ruleset_t ruleset);
uint32_t CompPolicy_DefaultMaskForRuleset(comp_ruleset_t ruleset);
uint32_t CompPolicy_ResolveMask(comp_ruleset_t ruleset, uint32_t custom_flags);
bool CompPolicy_FormatServerRule(comp_ruleset_t ruleset, uint32_t custom_flags,
                                 char *out, size_t out_size);
bool CompPolicy_ParseServerRule(const char *rule_str, comp_policy_state_t *out);
bool CompPolicy_FlagAllowed(const comp_policy_state_t *state,
                            comp_policy_flag_t flag,
                            bool live_player_in_mp);
size_t CompPolicy_FormatSummary(const comp_policy_state_t *state,
                                char *out, size_t out_size);

/* Global active client-side competitive policy state (updated from serverinfo/crule). */
void CompPolicy_ClientReset(void);
void CompPolicy_ClientSetFromServerRule(const char *rule_str);
void CompPolicy_ClientGetState(comp_policy_state_t *out);
bool CompPolicy_ClientAllows(comp_policy_flag_t flag, bool live_player_in_mp);

#ifdef __cplusplus
}
#endif

#endif /* COMMON_COMP_POLICY_H */
