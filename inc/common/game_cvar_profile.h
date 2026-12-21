/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "common/game_profile.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Single source of truth for per-profile engine cvar contracts across all
 * registered fnTech2 profiles:
 *
 *  1. Policy rules (default-value overrides & flag adjustments) — applied
 *     automatically by Cvar_Get() once a profile is active, and re-applied
 *     by Cvar_ApplyProfilePolicy() to cvars created before Com_InitGameProfile().
 *  2. Profile-scoped cvar specs — documents game-specific engine cvars and
 *     drives pre-config early registration (Cvar_RegisterProfileEarlyCvars()).
 *  3. Post-default.cfg sanitization rules — neutralizes legacy retail
 *     default.cfg settings strictly after retail default.cfg and strictly
 *     before the user's fntech2_<profile>.cfg.
 *  4. Authoritative per-profile default UDP/TCP server port table.
 */

typedef uint64_t fntech2_profile_mask_t;

#define FNTECH2_PROFILE_BIT(id)   (1ULL << (unsigned)(id))

typedef enum fntech2_cvar_exec_mode_e {
    FNTECH2_CVAR_MODE_ANY = 0,       /* Applies to both client and dedicated builds */
    FNTECH2_CVAR_MODE_CLIENT_ONLY,   /* Applies only when !COM_DEDICATED */
    FNTECH2_CVAR_MODE_DEDICATED_ONLY /* Applies only when COM_DEDICATED */
} fntech2_cvar_exec_mode_t;

typedef struct fntech2_cvar_policy_rule_s {
    const char                 *name;
    fntech2_profile_mask_t      profile_mask;
    fntech2_cvar_exec_mode_t    exec_mode;
    const char                 *default_value; /* NULL => preserve caller default */
    int                         flags_add;     /* Bits ORed into cvar flags */
    int                         flags_remove;  /* Bits cleared from cvar flags */
    const char                 *rationale;
} fntech2_cvar_policy_rule_t;

typedef struct fntech2_cvar_scope_spec_s {
    const char                 *name;
    fntech2_profile_mask_t      profile_mask;        /* Profiles where this cvar is in scope */
    fntech2_profile_mask_t      early_register_mask; /* Profiles registering before default.cfg */
    const char                 *default_value;
    int                         flags;
    const char                 *rationale;
} fntech2_cvar_scope_spec_t;

typedef enum fntech2_cvar_sanitize_op_e {
    FNTECH2_SANITIZE_FLOAT_LE = 0, /* Sanitize if current float value <= threshold */
    FNTECH2_SANITIZE_INT_NE,       /* Sanitize if current integer value != (int)threshold */
    FNTECH2_SANITIZE_ALWAYS        /* Always reset to safe_value after default.cfg */
} fntech2_cvar_sanitize_op_t;

typedef struct fntech2_cvar_sanitize_rule_s {
    const char                 *name;
    fntech2_profile_mask_t      profile_mask;
    fntech2_cvar_sanitize_op_t  op;
    float                       threshold;
    const char                 *safe_value;
    const char                 *rationale;
} fntech2_cvar_sanitize_rule_t;

typedef struct fntech2_cvar_resolved_s {
    const char  *default_value;
    int          flags;
    int          flags_add;
    int          flags_remove;
    bool         matched;
} fntech2_cvar_resolved_t;

/* Resolve effective default value and flags for (profile_id, dedicated, name).
 * Pure function safe for both engine runtime and standalone unit tests. */
fntech2_cvar_resolved_t Com_GameCvar_Resolve(fntech2_profile_id_t profile_id,
                                             bool dedicated,
                                             const char *name,
                                             const char *fallback_default,
                                             int fallback_flags);

/* Convenience helper returning only the resolved default string. */
const char *Com_GameCvar_DefaultForProfile(fntech2_profile_id_t profile_id,
                                           bool dedicated,
                                           const char *name,
                                           const char *fallback_default);

/* Resolve a profile key or common alias to fntech2_profile_id_t without C++ deps. */
fntech2_profile_id_t Com_GameCvar_ProfileIdForKey(const char *key);

/* Authoritative default network port for the supplied profile ID. */
int Com_GameCvar_DefaultPort(fntech2_profile_id_t profile_id);

/* Returns true if the cvar is either shared or allowed for profile_id. */
bool Com_GameCvar_IsAllowedForProfile(fntech2_profile_id_t profile_id,
                                      const char *name);

/* Pure evaluation of a post-default.cfg sanitization rule against a numeric value. */
bool Com_GameCvar_ShouldSanitize(const fntech2_cvar_sanitize_rule_t *rule,
                                 float float_val,
                                 int int_val);

/* Table introspection for diagnostics (cvarprofile command) and unit tests. */
size_t Com_GameCvar_PolicyRuleCount(void);
const fntech2_cvar_policy_rule_t *Com_GameCvar_PolicyRuleAt(size_t index);

size_t Com_GameCvar_ScopeSpecCount(void);
const fntech2_cvar_scope_spec_t *Com_GameCvar_ScopeSpecAt(size_t index);

size_t Com_GameCvar_SanitizeRuleCount(void);
const fntech2_cvar_sanitize_rule_t *Com_GameCvar_SanitizeRuleAt(size_t index);

#ifdef __cplusplus
}
#endif
