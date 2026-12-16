/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 1997-1998 Raven Software Corp.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/q1_muzzle.h"
#include "q1/q1_defs.h"
#include "q1/h2_defs.h"
#include "q1/hw_defs.h"
#include "client/pickup_visibility.h"
#include <string.h>

/* Measured 8-phase rotating 4-barrel gatling tip offsets (fwd, right, up) from
 * retail progs/v_nail2.mdl / progs/v_lava2.mdl (right = -mdl_y). */
static void q1_sng_barrel_offset(int frame, vec3_t out_ofs)
{
    static const float k_sng_phase[9][3] = {
        { 36.8f,  0.0f, -16.6f }, /* f0: idle center */
        { 36.8f,  2.8f, -13.9f }, /* f1: upper-right */
        { 36.8f, -3.4f, -16.3f }, /* f2: mid-left */
        { 36.8f,  2.7f, -18.9f }, /* f3: lower-right */
        { 36.8f,  0.0f, -13.1f }, /* f4: top */
        { 36.8f, -2.6f, -19.1f }, /* f5: lower-left */
        { 36.8f,  3.4f, -16.7f }, /* f6: mid-right */
        { 36.8f, -2.4f, -14.0f }, /* f7: upper-left */
        { 36.8f,  0.0f, -20.1f }, /* f8: bottom */
    };
    int idx = (frame >= 1 && frame <= 8) ? frame : 0;
    VectorCopy(k_sng_phase[idx], out_ofs);
}

/* Measured alternating twin-barrel offsets (fwd, right, up) from retail
 * progs/v_nail.mdl / progs/v_lava.mdl (odd frames = right barrel, even = left). */
static void q1_nail_barrel_offset(int frame, vec3_t out_ofs)
{
    if (frame <= 0) {
        VectorSet(out_ofs, 31.2f, 0.0f, -13.4f);
    } else if (frame & 1) {
        VectorSet(out_ofs, 31.2f, 3.85f, -13.2f);
    } else {
        VectorSet(out_ofs, 31.2f, -3.95f, -12.9f);
    }
}

static bool q1_stem_has(const char *stem, const char *needle)
{
    return (stem && stem[0] && needle && needle[0] && Q_stristr(stem, needle) != NULL);
}

static bool q1_resolve_hexen2_weapon(const char *stem,
                                     int active_weapon,
                                     int h2_playerclass,
                                     bool h2_tome_active,
                                     const float *fallback_mdl_tip,
                                     q1_weapon_muzzle_info_t *out)
{
    /* Default arcane cast */
    out->style = CL_FX_MUZZLE_MAGIC;
    VectorSet(out->tint, 0.48f, 0.80f, 1.0f);
    VectorSet(out->dlight_tint, 0.58f, 0.82f, 1.0f);
    out->scale = 0.96f;
    out->muzzle_flags = 0;
    out->bullet_tracers = 0;
    VectorSet(out->barrel_ofs, 25.0f, 0.0f, -9.0f);
    out->is_melee = false;

    bool matched = false;

    /* 1. Exact viewmodel stem identification (covers data1, portals, hw, Siege) */
    if (stem && stem[0]) {
        if (q1_stem_has(stem, "purifier")) {
            out->style = CL_FX_MUZZLE_MAGIC;
            out->muzzle_flags = CL_FX_MUZZLE_TWIN;
            VectorSet(out->tint, 1.0f, 0.84f, 0.26f);
            VectorSet(out->dlight_tint, 1.0f, 0.86f, 0.38f);
            out->scale = 1.14f;
            VectorSet(out->barrel_ofs, 26.5f, 0.0f, -9.0f);
            matched = true;
        } else if (q1_stem_has(stem, "vorpal")) {
            out->style = CL_FX_MUZZLE_MAGIC;
            VectorSet(out->tint, 0.36f, 0.82f, 1.0f);
            VectorSet(out->dlight_tint, 0.48f, 0.84f, 1.0f);
            out->scale = 0.98f;
            VectorSet(out->barrel_ofs, 24.5f, 1.5f, -8.5f);
            matched = true;
        } else if (q1_stem_has(stem, "gauntlet") || q1_stem_has(stem, "guntlet")) {
            if (h2_tome_active) {
                out->style = CL_FX_MUZZLE_MAGIC;
                VectorSet(out->tint, 1.0f, 0.86f, 0.36f);
                VectorSet(out->dlight_tint, 1.0f, 0.88f, 0.45f);
                out->scale = 0.92f;
                VectorSet(out->barrel_ofs, 20.0f, 0.0f, -8.5f);
            } else {
                out->style = CL_FX_MUZZLE_NONE;
                out->is_melee = true;
            }
            matched = true;
        } else if (q1_stem_has(stem, "warhamer") || q1_stem_has(stem, "hammer")) {
            if (h2_tome_active) {
                out->style = CL_FX_MUZZLE_LIGHTNING;
                VectorSet(out->tint, 0.56f, 0.88f, 1.0f);
                VectorSet(out->dlight_tint, 0.62f, 0.88f, 1.0f);
                out->scale = 1.08f;
                VectorSet(out->barrel_ofs, 26.0f, 2.0f, -9.0f);
            } else {
                out->style = CL_FX_MUZZLE_NONE;
                out->is_melee = true;
            }
            matched = true;
        } else if (q1_stem_has(stem, "icestaff") || q1_stem_has(stem, "icemace")) {
            out->style = CL_FX_MUZZLE_MAGIC;
            VectorSet(out->tint, 0.42f, 0.90f, 1.0f);
            VectorSet(out->dlight_tint, 0.50f, 0.90f, 1.0f);
            out->scale = 1.04f;
            VectorSet(out->barrel_ofs, 26.5f, 1.5f, -9.5f);
            matched = true;
        } else if (q1_stem_has(stem, "meteor")) {
            out->style = CL_FX_MUZZLE_FLAME;
            VectorSet(out->tint, 1.0f, 0.46f, 0.12f);
            VectorSet(out->dlight_tint, 1.0f, 0.58f, 0.22f);
            out->scale = 1.14f;
            VectorSet(out->barrel_ofs, 28.0f, 1.5f, -9.5f);
            matched = true;
        } else if (q1_stem_has(stem, "sunstaff") || q1_stem_has(stem, "lightbr")) {
            out->style = CL_FX_MUZZLE_HEATBEAM;
            VectorSet(out->tint, 1.0f, 0.88f, 0.28f);
            VectorSet(out->dlight_tint, 1.0f, 0.90f, 0.40f);
            out->scale = 1.18f;
            VectorSet(out->barrel_ofs, 28.0f, 1.0f, -9.5f);
            matched = true;
        } else if (q1_stem_has(stem, "sickle")) {
            out->style = CL_FX_MUZZLE_NONE;
            out->is_melee = true;
            matched = true;
        } else if (q1_stem_has(stem, "spllbook") || q1_stem_has(stem, "spellbook")) {
            /* Necromancer Weapon 2 = Magic Missiles (sapphire), Weapon 3 = Bone Shards (spectral teal) */
            out->style = CL_FX_MUZZLE_MAGIC;
            if (active_weapon == 4) {
                VectorSet(out->tint, 0.76f, 0.94f, 0.96f);
                VectorSet(out->dlight_tint, 0.80f, 0.94f, 0.98f);
                out->scale = 1.06f;
            } else {
                VectorSet(out->tint, 0.30f, 0.62f, 1.0f);
                VectorSet(out->dlight_tint, 0.42f, 0.70f, 1.0f);
                out->scale = 0.98f;
            }
            VectorSet(out->barrel_ofs, 24.0f, 0.0f, -8.5f);
            matched = true;
        } else if (q1_stem_has(stem, "bone")) {
            out->style = CL_FX_MUZZLE_MAGIC;
            VectorSet(out->tint, 0.76f, 0.94f, 0.96f);
            VectorSet(out->dlight_tint, 0.80f, 0.94f, 0.98f);
            out->scale = 1.06f;
            VectorSet(out->barrel_ofs, 24.0f, 0.0f, -8.5f);
            matched = true;
        } else if (q1_stem_has(stem, "ravenstf") || q1_stem_has(stem, "raven")) {
            out->style = CL_FX_MUZZLE_MAGIC;
            VectorSet(out->tint, 0.72f, 0.28f, 1.0f);
            VectorSet(out->dlight_tint, 0.78f, 0.42f, 1.0f);
            out->scale = 1.16f;
            VectorSet(out->barrel_ofs, 28.0f, 1.5f, -9.5f);
            matched = true;
        } else if (q1_stem_has(stem, "punchdgr") || q1_stem_has(stem, "dagger")) {
            out->style = CL_FX_MUZZLE_NONE;
            out->is_melee = true;
            matched = true;
        } else if (q1_stem_has(stem, "crossbow") || q1_stem_has(stem, "xbow")) {
            out->style = CL_FX_MUZZLE_FLECHETTE;
            if (h2_tome_active) {
                VectorSet(out->tint, 1.0f, 0.52f, 0.14f);
                VectorSet(out->dlight_tint, 1.0f, 0.62f, 0.22f);
            } else {
                VectorSet(out->tint, 1.0f, 0.78f, 0.30f);
                VectorSet(out->dlight_tint, 1.0f, 0.82f, 0.42f);
            }
            out->scale = 0.96f;
            VectorSet(out->barrel_ofs, 24.0f, 0.0f, -9.0f);
            matched = true;
        } else if (q1_stem_has(stem, "v_assgr") || q1_stem_has(stem, "assgren") || q1_stem_has(stem, "grenade")) {
            out->style = CL_FX_MUZZLE_MAGIC;
            VectorSet(out->tint, 0.30f, 0.96f, 0.40f);
            VectorSet(out->dlight_tint, 0.42f, 0.96f, 0.48f);
            out->scale = 0.94f;
            VectorSet(out->barrel_ofs, 22.0f, 2.0f, -9.0f);
            matched = true;
        } else if (q1_stem_has(stem, "scarabst") || q1_stem_has(stem, "setstaff")) {
            out->style = CL_FX_MUZZLE_PLASMA;
            VectorSet(out->tint, 0.96f, 0.84f, 0.22f);
            VectorSet(out->dlight_tint, 1.0f, 0.86f, 0.34f);
            out->scale = 1.16f;
            VectorSet(out->barrel_ofs, 28.0f, 1.5f, -9.5f);
            matched = true;
        } else if (q1_stem_has(stem, "sucwp1") || q1_stem_has(stem, "bloodfir")) {
            /* Demoness W1: Blood Fire */
            out->style = CL_FX_MUZZLE_FLAME;
            VectorSet(out->tint, 1.0f, 0.32f, 0.14f);
            VectorSet(out->dlight_tint, 1.0f, 0.44f, 0.20f);
            out->scale = 0.96f;
            VectorSet(out->barrel_ofs, 22.0f, 0.0f, -8.5f);
            matched = true;
        } else if (q1_stem_has(stem, "sucwp2") || q1_stem_has(stem, "acid")) {
            /* Demoness W2: Acid Rune */
            out->style = CL_FX_MUZZLE_MAGIC;
            VectorSet(out->tint, 0.34f, 1.0f, 0.24f);
            VectorSet(out->dlight_tint, 0.44f, 1.0f, 0.36f);
            out->scale = 1.04f;
            VectorSet(out->barrel_ofs, 22.0f, 0.0f, -8.5f);
            matched = true;
        } else if (q1_stem_has(stem, "sucwp3") || q1_stem_has(stem, "flameorb") || q1_stem_has(stem, "v_flame")) {
            /* Demoness W3: Firestorm */
            out->style = CL_FX_MUZZLE_FLAME;
            VectorSet(out->tint, 1.0f, 0.50f, 0.10f);
            VectorSet(out->dlight_tint, 1.0f, 0.60f, 0.20f);
            out->scale = 1.16f;
            VectorSet(out->barrel_ofs, 24.0f, 0.0f, -8.5f);
            matched = true;
        } else if (q1_stem_has(stem, "sucwp4") || q1_stem_has(stem, "tempest")) {
            /* Demoness W4: Tempest's Staff */
            out->style = CL_FX_MUZZLE_LIGHTNING;
            VectorSet(out->tint, 0.46f, 0.84f, 1.0f);
            VectorSet(out->dlight_tint, 0.55f, 0.86f, 1.0f);
            out->scale = 1.18f;
            VectorSet(out->barrel_ofs, 28.0f, 1.0f, -9.0f);
            matched = true;
        } else if (q1_stem_has(stem, "axe")) {
            /* Paladin W3: Enchanted throwing Axe */
            out->style = CL_FX_MUZZLE_MAGIC;
            VectorSet(out->tint, 0.54f, 0.82f, 1.0f);
            VectorSet(out->dlight_tint, 0.62f, 0.86f, 1.0f);
            out->scale = 1.00f;
            VectorSet(out->barrel_ofs, 24.0f, 2.0f, -8.0f);
            matched = true;
        }
    }

    /* 2. Fallback by (playerclass, active_weapon bitmask 1/2/4/8) when model stem is unknown/absent */
    if (!matched) {
        if (fallback_mdl_tip) {
            out->barrel_ofs[0] = Q_clipf(fallback_mdl_tip[0], 12.0f, 48.0f);
            out->barrel_ofs[1] = Q_clipf(-fallback_mdl_tip[1], -10.0f, 10.0f);
            out->barrel_ofs[2] = Q_clipf(fallback_mdl_tip[2], -20.0f, 4.0f);
        }
        switch (h2_playerclass) {
        case H2_CLASS_PALADIN:
            if (active_weapon == 8) {
                out->style = CL_FX_MUZZLE_MAGIC;
                out->muzzle_flags = CL_FX_MUZZLE_TWIN;
                VectorSet(out->tint, 1.0f, 0.84f, 0.26f);
                VectorSet(out->dlight_tint, 1.0f, 0.86f, 0.38f);
                out->scale = 1.14f;
            } else if (active_weapon == 4) {
                out->style = CL_FX_MUZZLE_MAGIC;
                VectorSet(out->tint, 0.54f, 0.82f, 1.0f);
                VectorSet(out->dlight_tint, 0.62f, 0.86f, 1.0f);
            } else if (active_weapon == 2) {
                out->style = CL_FX_MUZZLE_MAGIC;
                VectorSet(out->tint, 0.36f, 0.82f, 1.0f);
                VectorSet(out->dlight_tint, 0.48f, 0.84f, 1.0f);
            } else if (active_weapon == 1 && !h2_tome_active) {
                out->style = CL_FX_MUZZLE_NONE;
                out->is_melee = true;
            }
            break;
        case H2_CLASS_CRUSADER:
            if (active_weapon == 8) {
                out->style = CL_FX_MUZZLE_HEATBEAM;
                VectorSet(out->tint, 1.0f, 0.88f, 0.28f);
                VectorSet(out->dlight_tint, 1.0f, 0.90f, 0.40f);
                out->scale = 1.18f;
            } else if (active_weapon == 4) {
                out->style = CL_FX_MUZZLE_FLAME;
                VectorSet(out->tint, 1.0f, 0.46f, 0.12f);
                VectorSet(out->dlight_tint, 1.0f, 0.58f, 0.22f);
                out->scale = 1.14f;
            } else if (active_weapon == 2) {
                out->style = CL_FX_MUZZLE_MAGIC;
                VectorSet(out->tint, 0.42f, 0.90f, 1.0f);
                VectorSet(out->dlight_tint, 0.50f, 0.90f, 1.0f);
                out->scale = 1.04f;
            } else if (active_weapon == 1) {
                if (h2_tome_active) {
                    out->style = CL_FX_MUZZLE_LIGHTNING;
                    VectorSet(out->tint, 0.56f, 0.88f, 1.0f);
                    VectorSet(out->dlight_tint, 0.62f, 0.88f, 1.0f);
                } else {
                    out->style = CL_FX_MUZZLE_NONE;
                    out->is_melee = true;
                }
            }
            break;
        case H2_CLASS_NECROMANCER:
            if (active_weapon == 8) {
                out->style = CL_FX_MUZZLE_MAGIC;
                VectorSet(out->tint, 0.72f, 0.28f, 1.0f);
                VectorSet(out->dlight_tint, 0.78f, 0.42f, 1.0f);
                out->scale = 1.16f;
            } else if (active_weapon == 4) {
                out->style = CL_FX_MUZZLE_MAGIC;
                VectorSet(out->tint, 0.76f, 0.94f, 0.96f);
                VectorSet(out->dlight_tint, 0.80f, 0.94f, 0.98f);
                out->scale = 1.06f;
            } else if (active_weapon == 2) {
                out->style = CL_FX_MUZZLE_MAGIC;
                VectorSet(out->tint, 0.30f, 0.62f, 1.0f);
                VectorSet(out->dlight_tint, 0.42f, 0.70f, 1.0f);
            } else if (active_weapon == 1) {
                out->style = CL_FX_MUZZLE_NONE;
                out->is_melee = true;
            }
            break;
        case H2_CLASS_ASSASSIN:
            if (active_weapon == 8) {
                out->style = CL_FX_MUZZLE_PLASMA;
                VectorSet(out->tint, 0.96f, 0.84f, 0.22f);
                VectorSet(out->dlight_tint, 1.0f, 0.86f, 0.34f);
                out->scale = 1.16f;
            } else if (active_weapon == 4) {
                out->style = CL_FX_MUZZLE_MAGIC;
                VectorSet(out->tint, 0.30f, 0.96f, 0.40f);
                VectorSet(out->dlight_tint, 0.42f, 0.96f, 0.48f);
            } else if (active_weapon == 2) {
                out->style = CL_FX_MUZZLE_FLECHETTE;
                VectorSet(out->tint, 1.0f, 0.78f, 0.30f);
                VectorSet(out->dlight_tint, 1.0f, 0.82f, 0.42f);
            } else if (active_weapon == 1) {
                out->style = CL_FX_MUZZLE_NONE;
                out->is_melee = true;
            }
            break;
        case H2_CLASS_DEMONESS:
            if (active_weapon == 8) {
                out->style = CL_FX_MUZZLE_LIGHTNING;
                VectorSet(out->tint, 0.46f, 0.84f, 1.0f);
                VectorSet(out->dlight_tint, 0.55f, 0.86f, 1.0f);
                out->scale = 1.18f;
            } else if (active_weapon == 4) {
                out->style = CL_FX_MUZZLE_FLAME;
                VectorSet(out->tint, 1.0f, 0.50f, 0.10f);
                VectorSet(out->dlight_tint, 1.0f, 0.60f, 0.20f);
                out->scale = 1.16f;
            } else if (active_weapon == 2) {
                out->style = CL_FX_MUZZLE_MAGIC;
                VectorSet(out->tint, 0.34f, 1.0f, 0.24f);
                VectorSet(out->dlight_tint, 0.44f, 1.0f, 0.36f);
                out->scale = 1.04f;
            } else {
                out->style = CL_FX_MUZZLE_FLAME;
                VectorSet(out->tint, 1.0f, 0.32f, 0.14f);
                VectorSet(out->dlight_tint, 1.0f, 0.44f, 0.20f);
            }
            break;
        case HW_CLASS_DWARF:
            if (active_weapon == 8) {
                out->style = CL_FX_MUZZLE_ROCKET;
                VectorSet(out->tint, 1.0f, 0.62f, 0.18f);
                VectorSet(out->dlight_tint, 1.0f, 0.68f, 0.26f);
                out->scale = 1.20f;
            } else if (active_weapon == 4) {
                out->style = CL_FX_MUZZLE_FLAME;
                VectorSet(out->tint, 1.0f, 0.52f, 0.12f);
                VectorSet(out->dlight_tint, 1.0f, 0.60f, 0.20f);
                out->scale = 1.15f;
            } else if (active_weapon == 2) {
                out->style = CL_FX_MUZZLE_FLECHETTE;
                VectorSet(out->tint, 1.0f, 0.74f, 0.28f);
                VectorSet(out->dlight_tint, 1.0f, 0.80f, 0.40f);
            } else if (active_weapon == 1) {
                out->style = CL_FX_MUZZLE_NONE;
                out->is_melee = true;
            }
            break;
        default:
            break;
        }
    }

    /* Tome of Power empowers non-melee casts with expanded corona & brighter brilliance */
    if (h2_tome_active && out->style != CL_FX_MUZZLE_NONE) {
        out->scale = min(out->scale * 1.24f, 1.65f);
        for (int k = 0; k < 3; k++) {
            out->tint[k] = min(out->tint[k] * 1.12f + 0.08f, 1.0f);
            out->dlight_tint[k] = min(out->dlight_tint[k] * 1.08f + 0.06f, 1.0f);
        }
    }
    return (out->style != CL_FX_MUZZLE_NONE);
}

bool Q1_ResolveWeaponMuzzle(bool is_hexen2_family,
                            const char *viewmodel_name,
                            int active_weapon,
                            int viewmodel_frame,
                            int h2_playerclass,
                            bool h2_tome_active,
                            const float *fallback_mdl_tip,
                            q1_weapon_muzzle_info_t *out_info)
{
    if (!out_info) {
        return false;
    }
    memset(out_info, 0, sizeof(*out_info));
    const char *stem = (viewmodel_name && viewmodel_name[0]) ? COM_SkipPath(viewmodel_name) : "";

    if (is_hexen2_family) {
        return q1_resolve_hexen2_weapon(stem, active_weapon, h2_playerclass,
                                        h2_tome_active, fallback_mdl_tip, out_info);
    }

    /* Default fallback for unknown Quake-family firearm */
    out_info->style = CL_FX_MUZZLE_BULLET;
    VectorSet(out_info->tint, 1.0f, 0.78f, 0.30f);
    VectorSet(out_info->dlight_tint, 1.0f, 0.85f, 0.50f);
    out_info->scale = 0.95f;
    VectorSet(out_info->barrel_ofs, 24.0f, 0.0f, -10.5f);

    /* 1. Exact viewmodel stem match FIRST (disambiguates colliding Rogue bit 4096
     *    and covers Hipnotic, Rogue, Q1RE MG3, CTF, and Arcane Dimensions cleanly). */
    if (stem[0]) {
        if (q1_stem_has(stem, "v_shot3")) {
            /* Arcane Dimensions Widowmaker Triple-Barrel Shotgun */
            out_info->style = CL_FX_MUZZLE_TRIPLE_SHOTGUN;
            VectorSet(out_info->tint, 1.0f, 0.72f, 0.22f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.80f, 0.40f);
            out_info->scale = 1.20f;
            out_info->bullet_tracers = 12;
            VectorSet(out_info->barrel_ofs, 16.5f, 0.0f, -8.3f);
            return true;
        }
        if (q1_stem_has(stem, "v_shot2") || q1_stem_has(stem, "v_bloodshot2")) {
            out_info->style = CL_FX_MUZZLE_SUPER_SHOTGUN;
            VectorSet(out_info->tint, 1.0f, 0.74f, 0.24f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.80f, 0.42f);
            out_info->scale = 1.14f;
            out_info->bullet_tracers = 10;
            VectorSet(out_info->barrel_ofs, 15.0f, 0.0f, -8.2f);
            return true;
        }
        if (q1_stem_has(stem, "v_shot") || q1_stem_has(stem, "v_bloodshot") || q1_stem_has(stem, "v_zershot")) {
            out_info->style = CL_FX_MUZZLE_SHOTGUN;
            VectorSet(out_info->tint, 1.0f, 0.78f, 0.30f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.84f, 0.48f);
            out_info->scale = 1.00f;
            out_info->bullet_tracers = 6;
            VectorSet(out_info->barrel_ofs, 21.8f, 0.0f, -9.8f);
            return true;
        }
        if (q1_stem_has(stem, "v_lava2")) {
            /* Dissolution of Eternity: Lava Super Nailgun (rotating 4-barrel) */
            out_info->style = CL_FX_MUZZLE_LAVA_NAIL;
            VectorSet(out_info->tint, 1.0f, 0.34f, 0.06f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.48f, 0.16f);
            out_info->scale = 1.08f;
            q1_sng_barrel_offset(viewmodel_frame, out_info->barrel_ofs);
            return true;
        }
        if (q1_stem_has(stem, "v_lava")) {
            /* Dissolution of Eternity: Lava Nailgun (alternating left/right barrels) */
            out_info->style = CL_FX_MUZZLE_LAVA_NAIL;
            VectorSet(out_info->tint, 1.0f, 0.38f, 0.08f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.52f, 0.18f);
            out_info->scale = 0.96f;
            q1_nail_barrel_offset(viewmodel_frame, out_info->barrel_ofs);
            return true;
        }
        if (q1_stem_has(stem, "v_nail2")) {
            /* Super Nailgun (rotating 4-barrel perforator) */
            out_info->style = CL_FX_MUZZLE_NAILGUN;
            VectorSet(out_info->tint, 1.0f, 0.80f, 0.30f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.84f, 0.48f);
            out_info->scale = 1.02f;
            q1_sng_barrel_offset(viewmodel_frame, out_info->barrel_ofs);
            return true;
        }
        if (q1_stem_has(stem, "v_nail")) {
            /* Nailgun (alternating left/right barrels) */
            out_info->style = CL_FX_MUZZLE_NAILGUN;
            VectorSet(out_info->tint, 1.0f, 0.76f, 0.28f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.82f, 0.46f);
            out_info->scale = 0.90f;
            q1_nail_barrel_offset(viewmodel_frame, out_info->barrel_ofs);
            return true;
        }
        if (q1_stem_has(stem, "v_multi2")) {
            /* Dissolution of Eternity: Multi-Rocket Launcher */
            out_info->style = CL_FX_MUZZLE_ROCKET;
            out_info->muzzle_flags = CL_FX_MUZZLE_TWIN;
            VectorSet(out_info->tint, 1.0f, 0.46f, 0.10f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.58f, 0.22f);
            out_info->scale = 1.24f;
            VectorSet(out_info->barrel_ofs, 48.5f, 0.0f, -17.8f);
            return true;
        }
        if (q1_stem_has(stem, "v_rock2")) {
            /* Rocket Launcher */
            out_info->style = CL_FX_MUZZLE_ROCKET;
            VectorSet(out_info->tint, 1.0f, 0.54f, 0.16f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.66f, 0.28f);
            out_info->scale = 1.20f;
            VectorSet(out_info->barrel_ofs, 48.5f, 0.0f, -17.8f);
            return true;
        }
        if (q1_stem_has(stem, "v_multi")) {
            /* Dissolution of Eternity: Multi-Grenade Launcher */
            out_info->style = CL_FX_MUZZLE_GRENADE;
            VectorSet(out_info->tint, 1.0f, 0.50f, 0.12f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.62f, 0.24f);
            out_info->scale = 1.12f;
            VectorSet(out_info->barrel_ofs, 24.2f, 0.0f, -10.4f);
            return true;
        }
        if (q1_stem_has(stem, "v_prox")) {
            /* Scourge of Armagon: Proximity Gun */
            out_info->style = CL_FX_MUZZLE_GRENADE;
            VectorSet(out_info->tint, 1.0f, 0.62f, 0.18f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.72f, 0.34f);
            out_info->scale = 1.04f;
            VectorSet(out_info->barrel_ofs, 24.2f, 0.0f, -10.4f);
            return true;
        }
        if (q1_stem_has(stem, "v_rock")) {
            /* Grenade Launcher */
            out_info->style = CL_FX_MUZZLE_GRENADE;
            VectorSet(out_info->tint, 1.0f, 0.58f, 0.18f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.70f, 0.32f);
            out_info->scale = 1.04f;
            VectorSet(out_info->barrel_ofs, 24.2f, 0.0f, -10.4f);
            return true;
        }
        if (q1_stem_has(stem, "v_plasma")) {
            /* Dissolution of Eternity / Arcane Dimensions: Plasma Gun */
            out_info->style = CL_FX_MUZZLE_PLASMA;
            VectorSet(out_info->tint, 0.36f, 0.76f, 1.0f);
            VectorSet(out_info->dlight_tint, 0.45f, 0.80f, 1.0f);
            out_info->scale = 1.16f;
            if (fallback_mdl_tip) {
                out_info->barrel_ofs[0] = Q_clipf(fallback_mdl_tip[0] + 0.6f, 18.0f, 48.0f);
                out_info->barrel_ofs[1] = Q_clipf(-fallback_mdl_tip[1], -6.0f, 6.0f);
                out_info->barrel_ofs[2] = Q_clipf(fallback_mdl_tip[2], -18.0f, -4.0f);
            } else {
                VectorSet(out_info->barrel_ofs, 28.5f, 0.0f, -11.4f);
            }
            return true;
        }
        if (q1_stem_has(stem, "v_light")) {
            /* Thunderbolt / Lightning Gun */
            out_info->style = CL_FX_MUZZLE_LIGHTNING;
            VectorSet(out_info->tint, 0.50f, 0.88f, 1.0f);
            VectorSet(out_info->dlight_tint, 0.55f, 0.86f, 1.0f);
            out_info->scale = 1.10f;
            VectorSet(out_info->barrel_ofs, 28.5f, 0.0f, -11.4f);
            return true;
        }
        if (q1_stem_has(stem, "v_laserg")) {
            /* Scourge of Armagon / MG3: Laser Cannon (f1..3 twin lower, f4..6 top center) */
            out_info->style = CL_FX_MUZZLE_LASER;
            VectorSet(out_info->tint, 1.0f, 0.34f, 0.14f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.44f, 0.18f);
            out_info->scale = 1.18f;
            if (viewmodel_frame >= 4) {
                out_info->muzzle_flags = 0;
                VectorSet(out_info->barrel_ofs, 36.5f, 0.0f, -5.8f);
            } else {
                out_info->muzzle_flags = CL_FX_MUZZLE_TWIN;
                VectorSet(out_info->barrel_ofs, 37.5f, 0.0f, -8.8f);
            }
            return true;
        }
        if (q1_stem_has(stem, "v_hammer")) {
            /* Scourge of Armagon / MG3: Mjolnir (lightning slam discharge) */
            out_info->style = CL_FX_MUZZLE_LIGHTNING;
            VectorSet(out_info->tint, 0.52f, 0.86f, 1.0f);
            VectorSet(out_info->dlight_tint, 0.55f, 0.86f, 1.0f);
            out_info->scale = 1.16f;
            VectorSet(out_info->barrel_ofs, 38.0f, 2.0f, -13.0f);
            return true;
        }
        if (q1_stem_has(stem, "v_axe") || q1_stem_has(stem, "v_shadaxe") ||
            q1_stem_has(stem, "v_grpple") || q1_stem_has(stem, "v_star")) {
            out_info->style = CL_FX_MUZZLE_NONE;
            out_info->is_melee = true;
            return false;
        }
    }

    /* 2. Fallback by Q1_STAT_ACTIVEWEAPON bitmask (covers QuakeWorld & custom models) */
    const uint32_t aw = (uint32_t)active_weapon;
    if (fallback_mdl_tip) {
        out_info->barrel_ofs[0] = Q_clipf(fallback_mdl_tip[0], 12.0f, 54.0f);
        out_info->barrel_ofs[1] = Q_clipf(-fallback_mdl_tip[1], -10.0f, 10.0f);
        out_info->barrel_ofs[2] = Q_clipf(fallback_mdl_tip[2], -22.0f, 4.0f);
    }

    if (aw == Q1_IT_SHOTGUN) {
        out_info->style = CL_FX_MUZZLE_SHOTGUN;
        out_info->scale = 1.00f;
        out_info->bullet_tracers = 6;
        if (!fallback_mdl_tip) VectorSet(out_info->barrel_ofs, 21.8f, 0.0f, -9.8f);
    } else if (aw == Q1_IT_SUPER_SHOTGUN) {
        out_info->style = CL_FX_MUZZLE_SUPER_SHOTGUN;
        VectorSet(out_info->tint, 1.0f, 0.74f, 0.24f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.80f, 0.42f);
        out_info->scale = 1.14f;
        out_info->bullet_tracers = 10;
        if (!fallback_mdl_tip) VectorSet(out_info->barrel_ofs, 15.0f, 0.0f, -8.2f);
    } else if (aw == Q1_IT_NAILGUN) {
        out_info->style = CL_FX_MUZZLE_NAILGUN;
        out_info->scale = 0.90f;
        if (!fallback_mdl_tip) q1_nail_barrel_offset(viewmodel_frame, out_info->barrel_ofs);
    } else if (aw == Q1_IT_SUPER_NAILGUN) {
        out_info->style = CL_FX_MUZZLE_NAILGUN;
        out_info->scale = 1.02f;
        if (!fallback_mdl_tip) q1_sng_barrel_offset(viewmodel_frame, out_info->barrel_ofs);
    } else if (aw == Q1_IT_GRENADE_LAUNCHER) {
        out_info->style = CL_FX_MUZZLE_GRENADE;
        VectorSet(out_info->tint, 1.0f, 0.58f, 0.18f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.70f, 0.32f);
        out_info->scale = 1.04f;
        if (!fallback_mdl_tip) VectorSet(out_info->barrel_ofs, 24.2f, 0.0f, -10.4f);
    } else if (aw == Q1_IT_ROCKET_LAUNCHER) {
        out_info->style = CL_FX_MUZZLE_ROCKET;
        VectorSet(out_info->tint, 1.0f, 0.54f, 0.16f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.66f, 0.28f);
        out_info->scale = 1.20f;
        if (!fallback_mdl_tip) VectorSet(out_info->barrel_ofs, 48.5f, 0.0f, -17.8f);
    } else if (aw == Q1_IT_LIGHTNING || aw == Q1_IT_SUPER_LIGHTNING) {
        out_info->style = CL_FX_MUZZLE_LIGHTNING;
        VectorSet(out_info->tint, 0.50f, 0.88f, 1.0f);
        VectorSet(out_info->dlight_tint, 0.55f, 0.86f, 1.0f);
        out_info->scale = 1.10f;
        if (!fallback_mdl_tip) VectorSet(out_info->barrel_ofs, 28.5f, 0.0f, -11.4f);
    } else if (aw == Q1_HIT_LASER_CANNON) {
        out_info->style = CL_FX_MUZZLE_LASER;
        VectorSet(out_info->tint, 1.0f, 0.34f, 0.14f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.44f, 0.18f);
        out_info->scale = 1.06f;
        out_info->muzzle_flags = (viewmodel_frame >= 4) ? 0 : CL_FX_MUZZLE_TWIN;
        if (!fallback_mdl_tip) VectorSet(out_info->barrel_ofs, 33.5f, 0.0f, -11.0f);
    } else if (aw == Q1_HIT_PROXIMITY_GUN) {
        out_info->style = CL_FX_MUZZLE_GRENADE;
        VectorSet(out_info->tint, 1.0f, 0.62f, 0.18f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.72f, 0.34f);
        out_info->scale = 1.04f;
        if (!fallback_mdl_tip) VectorSet(out_info->barrel_ofs, 24.2f, 0.0f, -10.4f);
    } else if (aw == Q1_RIT_LAVA_SUPER_NAILGUN) {
        out_info->style = CL_FX_MUZZLE_LAVA_NAIL;
        VectorSet(out_info->tint, 1.0f, 0.34f, 0.06f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.48f, 0.16f);
        out_info->scale = 1.08f;
        if (!fallback_mdl_tip) q1_sng_barrel_offset(viewmodel_frame, out_info->barrel_ofs);
    } else if (aw == Q1_RIT_MULTI_GRENADE) {
        out_info->style = CL_FX_MUZZLE_GRENADE;
        VectorSet(out_info->tint, 1.0f, 0.50f, 0.12f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.62f, 0.24f);
        out_info->scale = 1.12f;
        if (!fallback_mdl_tip) VectorSet(out_info->barrel_ofs, 24.2f, 0.0f, -10.4f);
    } else if (aw == Q1_RIT_MULTI_ROCKET) {
        out_info->style = CL_FX_MUZZLE_ROCKET;
        out_info->muzzle_flags = CL_FX_MUZZLE_TWIN;
        VectorSet(out_info->tint, 1.0f, 0.46f, 0.10f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.58f, 0.22f);
        out_info->scale = 1.24f;
        if (!fallback_mdl_tip) VectorSet(out_info->barrel_ofs, 48.5f, 0.0f, -17.8f);
    } else if (aw == Q1_RIT_PLASMA_GUN) {
        out_info->style = CL_FX_MUZZLE_PLASMA;
        VectorSet(out_info->tint, 0.36f, 0.76f, 1.0f);
        VectorSet(out_info->dlight_tint, 0.45f, 0.80f, 1.0f);
        out_info->scale = 1.16f;
        if (!fallback_mdl_tip) VectorSet(out_info->barrel_ofs, 28.5f, 0.0f, -11.4f);
    } else if (aw == Q1_IT_AXE) {
        /* Note: Q1_IT_AXE (4096) collides with Q1_RIT_LAVA_NAILGUN only if viewmodel stem was
         * unavailable; if EF_MUZZLEFLASH actually fired, treat as Lava Nailgun instead of suppressing. */
        out_info->style = CL_FX_MUZZLE_LAVA_NAIL;
        VectorSet(out_info->tint, 1.0f, 0.38f, 0.08f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.52f, 0.18f);
        out_info->scale = 0.96f;
        if (!fallback_mdl_tip) q1_nail_barrel_offset(viewmodel_frame, out_info->barrel_ofs);
    }

    return (out_info->style != CL_FX_MUZZLE_NONE);
}

bool Q1_ResolveMonsterMuzzle(bool is_hexen2_family,
                             const char *model_name,
                             uint8_t player_weapon_family,
                             q1_weapon_muzzle_info_t *out_info)
{
    if (!out_info) {
        return false;
    }
    memset(out_info, 0, sizeof(*out_info));
    const char *mname = model_name ? model_name : "";

    if (is_hexen2_family) {
        out_info->style = CL_FX_MUZZLE_MAGIC;
        VectorSet(out_info->tint, 0.56f, 0.80f, 1.0f);
        VectorSet(out_info->dlight_tint, 0.62f, 0.82f, 1.0f);
        out_info->scale = 0.96f;
        if (Q_stristr(mname, "imp") || Q_stristr(mname, "hydra") || Q_stristr(mname, "eidolon")) {
            out_info->style = CL_FX_MUZZLE_FLAME;
            VectorSet(out_info->tint, 1.0f, 0.45f, 0.14f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.55f, 0.22f);
            out_info->scale = 1.12f;
        } else if (Q_stristr(mname, "skullwiz") || Q_stristr(mname, "necro") || Q_stristr(mname, "lich")) {
            VectorSet(out_info->tint, 0.72f, 0.32f, 1.0f);
            VectorSet(out_info->dlight_tint, 0.76f, 0.44f, 1.0f);
        } else if (Q_stristr(mname, "medusa") || Q_stristr(mname, "spider") || Q_stristr(mname, "scorpion")) {
            VectorSet(out_info->tint, 0.36f, 0.96f, 0.32f);
            VectorSet(out_info->dlight_tint, 0.46f, 0.96f, 0.42f);
        } else if (Q_stristr(mname, "crusader") || Q_stristr(mname, "paladin") || Q_stristr(mname, "angel")) {
            VectorSet(out_info->tint, 1.0f, 0.86f, 0.32f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.88f, 0.42f);
        } else if (Q_stristr(mname, "succubus") || Q_stristr(mname, "demoness")) {
            out_info->style = CL_FX_MUZZLE_FLAME;
            VectorSet(out_info->tint, 1.0f, 0.34f, 0.16f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.48f, 0.24f);
        } else if (Q_stristr(mname, "archer") || Q_stristr(mname, "assassin")) {
            out_info->style = CL_FX_MUZZLE_FLECHETTE;
            VectorSet(out_info->tint, 1.0f, 0.76f, 0.30f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.82f, 0.44f);
        }
        return true;
    }

    out_info->style = CL_FX_MUZZLE_BULLET;
    VectorSet(out_info->tint, 1.0f, 0.80f, 0.32f);
    VectorSet(out_info->dlight_tint, 1.0f, 0.85f, 0.50f);
    out_info->scale = 0.96f;

    if (Q_stristr(mname, "enforcer")) {
        out_info->style = CL_FX_MUZZLE_BLASTER;
        VectorSet(out_info->tint, 1.0f, 0.88f, 0.24f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.90f, 0.36f);
    } else if (Q_stristr(mname, "soldier") || Q_stristr(mname, "army") || Q_stristr(mname, "grem")) {
        out_info->style = CL_FX_MUZZLE_SHOTGUN;
        out_info->bullet_tracers = 4;
    } else if (Q_stristr(mname, "ogre")) {
        out_info->style = CL_FX_MUZZLE_GRENADE;
        VectorSet(out_info->tint, 1.0f, 0.58f, 0.18f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.68f, 0.30f);
        out_info->scale = 1.08f;
    } else if (Q_stristr(mname, "shambler")) {
        out_info->style = CL_FX_MUZZLE_LIGHTNING;
        VectorSet(out_info->tint, 0.62f, 0.78f, 1.0f);
        VectorSet(out_info->dlight_tint, 0.65f, 0.80f, 1.0f);
        out_info->scale = 1.32f;
    } else if (Q_stristr(mname, "wizard")) {
        out_info->style = CL_FX_MUZZLE_MAGIC;
        VectorSet(out_info->tint, 0.46f, 0.96f, 0.32f);
        VectorSet(out_info->dlight_tint, 0.52f, 0.96f, 0.40f);
        out_info->scale = 0.98f;
    } else if (Q_stristr(mname, "shalrath")) {
        out_info->style = CL_FX_MUZZLE_MAGIC;
        VectorSet(out_info->tint, 0.74f, 0.30f, 1.0f);
        VectorSet(out_info->dlight_tint, 0.78f, 0.44f, 1.0f);
        out_info->scale = 1.12f;
    } else if (Q_stristr(mname, "hknight")) {
        out_info->style = CL_FX_MUZZLE_FLAME;
        VectorSet(out_info->tint, 1.0f, 0.52f, 0.14f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.62f, 0.24f);
        out_info->scale = 1.05f;
    } else if (Q_stristr(mname, "armagon")) {
        out_info->style = CL_FX_MUZZLE_LASER;
        out_info->muzzle_flags = CL_FX_MUZZLE_TWIN;
        VectorSet(out_info->tint, 1.0f, 0.38f, 0.14f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.48f, 0.20f);
        out_info->scale = 1.38f;
    } else if (Q_stristr(mname, "scorpio") || Q_stristr(mname, "scourge")) {
        out_info->style = CL_FX_MUZZLE_NAILGUN;
        out_info->scale = 1.05f;
    } else if (Q_stristr(mname, "dragon") || Q_stristr(mname, "boss")) {
        out_info->style = CL_FX_MUZZLE_ROCKET;
        VectorSet(out_info->tint, 1.0f, 0.42f, 0.10f);
        VectorSet(out_info->dlight_tint, 1.0f, 0.54f, 0.18f);
        out_info->scale = 1.50f;
    } else if (Q_stristr(mname, "wrath") || Q_stristr(mname, "overlord") || Q_stristr(mname, "morph")) {
        out_info->style = CL_FX_MUZZLE_PLASMA;
        VectorSet(out_info->tint, 0.52f, 0.74f, 1.0f);
        VectorSet(out_info->dlight_tint, 0.58f, 0.78f, 1.0f);
        out_info->scale = 1.15f;
    } else if (Q_stristr(mname, "player") || Q_stristr(mname, "playham")) {
        /* Remote multiplayer player: use tracked held weapon family when known */
        if (player_weapon_family == (uint8_t)PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM) {
            out_info->style = CL_FX_MUZZLE_LIGHTNING;
            VectorSet(out_info->tint, 0.50f, 0.88f, 1.0f);
            VectorSet(out_info->dlight_tint, 0.55f, 0.86f, 1.0f);
            out_info->scale = 1.05f;
        } else if (player_weapon_family == (uint8_t)PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER) {
            out_info->style = CL_FX_MUZZLE_ROCKET;
            VectorSet(out_info->tint, 1.0f, 0.54f, 0.16f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.66f, 0.28f);
            out_info->scale = 1.15f;
        } else if (player_weapon_family == (uint8_t)PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER ||
                   player_weapon_family == (uint8_t)PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER) {
            out_info->style = CL_FX_MUZZLE_GRENADE;
            VectorSet(out_info->tint, 1.0f, 0.58f, 0.18f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.70f, 0.32f);
            out_info->scale = 1.04f;
        } else if (player_weapon_family == (uint8_t)PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN) {
            out_info->style = CL_FX_MUZZLE_SUPER_SHOTGUN;
            out_info->scale = 1.10f;
        } else if (player_weapon_family == (uint8_t)PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN) {
            out_info->style = CL_FX_MUZZLE_SHOTGUN;
            out_info->scale = 1.02f;
        } else if (player_weapon_family == (uint8_t)PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER) {
            out_info->style = CL_FX_MUZZLE_LASER;
            VectorSet(out_info->tint, 1.0f, 0.34f, 0.14f);
            VectorSet(out_info->dlight_tint, 1.0f, 0.44f, 0.18f);
            out_info->scale = 1.05f;
        } else {
            out_info->style = CL_FX_MUZZLE_NAILGUN;
            out_info->scale = 0.96f;
        }
    }

    return true;
}

void Q1_ComputeViewmodelBarrelTip(const vec3_t vieworg,
                                  const vec3_t vm_origin,
                                  const vec3_t fwd,
                                  const vec3_t right,
                                  const vec3_t up,
                                  const vec3_t barrel_ofs,
                                  bool mirror_x,
                                  vec3_t out_tip,
                                  vec3_t out_right)
{
    vec3_t tip;
    VectorCopy(vm_origin, tip);
    VectorMA(tip, barrel_ofs[0], fwd, tip);
    VectorMA(tip, barrel_ofs[1], right, tip);
    VectorMA(tip, barrel_ofs[2], up, tip);

    if (mirror_x) {
        /* Viewmodel projection mirrors clip.x when left-handed ((hand==1 && cl_gun==1) || cl_gun==3).
         * Mirror the world point across the camera's forward-up plane so FX_FLAG_VIEW_MODEL aligns 1:1. */
        vec3_t rel;
        VectorSubtract(tip, vieworg, rel);
        float r_comp = DotProduct(rel, right);
        VectorMA(tip, -2.0f * r_comp, right, tip);
        if (out_right) {
            VectorNegate(right, out_right);
        }
    } else if (out_right) {
        VectorCopy(right, out_right);
    }

    VectorCopy(tip, out_tip);
}
