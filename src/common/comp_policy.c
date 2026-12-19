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

#include "common/comp_policy.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static comp_policy_state_t g_client_comp_policy = {
    .ruleset = COMP_RULESET_OPEN,
    .allowed_mask = COMP_ALLOW_ALL,
    .enforced = false
};

static int cp_stricmp(const char *a, const char *b)
{
    if (!a && !b)
        return 0;
    if (!a)
        return -1;
    if (!b)
        return 1;
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb)
            return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

comp_ruleset_t CompPolicy_ParseRulesetName(const char *name)
{
    if (!name || !name[0])
        return COMP_RULESET_OPEN;
    if (!cp_stricmp(name, "open") || !cp_stricmp(name, "default") || !cp_stricmp(name, "0"))
        return COMP_RULESET_OPEN;
    if (!cp_stricmp(name, "standard") || !cp_stricmp(name, "comp") || !cp_stricmp(name, "competitive") || !cp_stricmp(name, "1"))
        return COMP_RULESET_STANDARD;
    if (!cp_stricmp(name, "strict") || !cp_stricmp(name, "tournament") || !cp_stricmp(name, "league") || !cp_stricmp(name, "2"))
        return COMP_RULESET_STRICT;
    if (!cp_stricmp(name, "custom") || !cp_stricmp(name, "3"))
        return COMP_RULESET_CUSTOM;
    return COMP_RULESET_OPEN;
}

const char *CompPolicy_RulesetName(comp_ruleset_t ruleset)
{
    switch (ruleset) {
    case COMP_RULESET_STANDARD: return "standard";
    case COMP_RULESET_STRICT:   return "strict";
    case COMP_RULESET_CUSTOM:   return "custom";
    case COMP_RULESET_OPEN:
    default:                    return "open";
    }
}

uint32_t CompPolicy_DefaultMaskForRuleset(comp_ruleset_t ruleset)
{
    switch (ruleset) {
    case COMP_RULESET_STANDARD: return COMP_RULESET_STANDARD_MASK;
    case COMP_RULESET_STRICT:   return COMP_RULESET_STRICT_MASK;
    case COMP_RULESET_CUSTOM:
    case COMP_RULESET_OPEN:
    default:                    return COMP_ALLOW_ALL;
    }
}

uint32_t CompPolicy_ResolveMask(comp_ruleset_t ruleset, uint32_t custom_flags)
{
    if (ruleset == COMP_RULESET_CUSTOM)
        return custom_flags & COMP_ALLOW_ALL;
    return CompPolicy_DefaultMaskForRuleset(ruleset);
}

bool CompPolicy_FormatServerRule(comp_ruleset_t ruleset, uint32_t custom_flags,
                                 char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return false;
    if (ruleset == COMP_RULESET_OPEN) {
        out[0] = '\0';
        return true;
    }
    uint32_t mask = CompPolicy_ResolveMask(ruleset, custom_flags);
    int n = snprintf(out, out_size, "%s:%x", CompPolicy_RulesetName(ruleset), mask);
    return n > 0 && (size_t)n < out_size;
}

bool CompPolicy_ParseServerRule(const char *rule_str, comp_policy_state_t *out)
{
    if (!out)
        return false;

    out->ruleset = COMP_RULESET_OPEN;
    out->allowed_mask = COMP_ALLOW_ALL;
    out->enforced = false;

    if (!rule_str || !rule_str[0])
        return true;

    while (*rule_str && isspace((unsigned char)*rule_str))
        rule_str++;
    if (!rule_str[0])
        return true;

    char name_buf[32];
    const char *colon = strchr(rule_str, ':');
    size_t name_len = colon ? (size_t)(colon - rule_str) : strlen(rule_str);
    if (name_len == 0 || name_len >= sizeof(name_buf))
        return false;
    memcpy(name_buf, rule_str, name_len);
    name_buf[name_len] = '\0';

    /* Reject completely unknown non-empty rule tokens cleanly. */
    bool known = (!cp_stricmp(name_buf, "open") || !cp_stricmp(name_buf, "default") ||
                  !cp_stricmp(name_buf, "standard") || !cp_stricmp(name_buf, "comp") ||
                  !cp_stricmp(name_buf, "competitive") || !cp_stricmp(name_buf, "strict") ||
                  !cp_stricmp(name_buf, "tournament") || !cp_stricmp(name_buf, "league") ||
                  !cp_stricmp(name_buf, "custom"));
    if (!known)
        return false;

    comp_ruleset_t rs = CompPolicy_ParseRulesetName(name_buf);
    uint32_t mask = CompPolicy_DefaultMaskForRuleset(rs);

    if (colon) {
        const char *hex_str = colon + 1;
        if (!hex_str[0])
            return false;
        char *endp = NULL;
        unsigned long parsed = strtoul(hex_str, &endp, 16);
        if (endp == hex_str || *endp != '\0')
            return false;
        if (rs == COMP_RULESET_CUSTOM) {
            mask = (uint32_t)parsed & COMP_ALLOW_ALL;
        } else {
            /* Honor explicit server mask bits capped to the declared ruleset. */
            mask &= ((uint32_t)parsed & COMP_ALLOW_ALL);
        }
    }

    out->ruleset = rs;
    out->allowed_mask = mask;
    out->enforced = (rs != COMP_RULESET_OPEN);
    return true;
}

bool CompPolicy_FlagAllowed(const comp_policy_state_t *state,
                            comp_policy_flag_t flag,
                            bool live_player_in_mp)
{
    if (!live_player_in_mp)
        return true;
    if (!state || !state->enforced)
        return true;
    return (state->allowed_mask & (uint32_t)flag) != 0u;
}

size_t CompPolicy_FormatSummary(const comp_policy_state_t *state,
                                char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return 0;
    if (!state) {
        int n = snprintf(out, out_size, "open (unrestricted)");
        return (n > 0 && (size_t)n < out_size) ? (size_t)n : 0;
    }

    int n = snprintf(out, out_size,
                     "%s (mask=0x%03x enforced=%d: outline=%d rim=%d xray=%d simple=%d colored=%d vwep=%d bright=%d force=%d flat=%d latelook=%d)",
                     CompPolicy_RulesetName(state->ruleset),
                     state->allowed_mask,
                     state->enforced ? 1 : 0,
                     (state->allowed_mask & COMP_ALLOW_ENEMY_OUTLINE) ? 1 : 0,
                     (state->allowed_mask & COMP_ALLOW_ENEMY_RIMLIGHT) ? 1 : 0,
                     (state->allowed_mask & COMP_ALLOW_TEAM_XRAY) ? 1 : 0,
                     (state->allowed_mask & COMP_ALLOW_SIMPLE_PICKUPS) ? 1 : 0,
                     (state->allowed_mask & COMP_ALLOW_COLORED_PICKUPS) ? 1 : 0,
                     (state->allowed_mask & COMP_ALLOW_VWEP_SHADING) ? 1 : 0,
                     (state->allowed_mask & COMP_ALLOW_BRIGHTSKINS) ? 1 : 0,
                     (state->allowed_mask & COMP_ALLOW_FORCED_SKINS) ? 1 : 0,
                     (state->allowed_mask & COMP_ALLOW_DRAWFLAT) ? 1 : 0,
                     (state->allowed_mask & COMP_ALLOW_LATE_LOOK) ? 1 : 0);
    if (n < 0) {
        out[0] = '\0';
        return 0;
    }
    return ((size_t)n >= out_size) ? (out_size - 1) : (size_t)n;
}

void CompPolicy_ClientReset(void)
{
    g_client_comp_policy.ruleset = COMP_RULESET_OPEN;
    g_client_comp_policy.allowed_mask = COMP_ALLOW_ALL;
    g_client_comp_policy.enforced = false;
}

void CompPolicy_ClientSetFromServerRule(const char *rule_str)
{
    comp_policy_state_t parsed;
    if (CompPolicy_ParseServerRule(rule_str, &parsed)) {
        g_client_comp_policy = parsed;
    } else {
        CompPolicy_ClientReset();
    }
}

void CompPolicy_ClientGetState(comp_policy_state_t *out)
{
    if (out)
        *out = g_client_comp_policy;
}

bool CompPolicy_ClientAllows(comp_policy_flag_t flag, bool live_player_in_mp)
{
    return CompPolicy_FlagAllowed(&g_client_comp_policy, flag, live_player_in_mp);
}
