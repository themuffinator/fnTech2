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

#include "dk_local.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const dk_weapon_static_t dk_static_weapons[DK_WEAP_COUNT] = {
    [DK_WEAP_NONE] = {
        .id = DK_WEAP_NONE, .episode = 0, .slot = -1,
        .classname = "", .display_name = "None",
    },
    /* Episode 1 — San Francisco 2455 AD */
    [DK_WEAP_DISRUPTOR] = {
        .id = DK_WEAP_DISRUPTOR, .episode = 1, .slot = 0,
        .classname = "weapon_disruptor", .display_name = "Disruptor Glove",
        .ammo_classname = NULL,
        .view_model = "models/e1/w_tglove.dkm", .world_model = "models/e1/a_tazer.dkm",
        .ammo_model = NULL, .fire_sound = "global/we_zapa.wav",
        .fire_mode = DK_FIRE_MELEE, .damage = 55, .ammo_max = 0, .ammo_per_use = 0,
        .initial_ammo = 0, .speed = 0.0f, .range = 88.0f, .fire_interval = 0.45f,
        .pellets = 1, .splash_radius = 0.0f,
    },
    [DK_WEAP_IONBLASTER] = {
        .id = DK_WEAP_IONBLASTER, .episode = 1, .slot = 1,
        .classname = "weapon_ionblaster", .display_name = "Ion Blaster",
        .ammo_classname = "ammo_ionpack",
        .view_model = "models/e1/w_ionblaster.dkm", .world_model = "models/e1/a_ion.dkm",
        .ammo_model = "models/e1/wa_ion.dkm", .fire_sound = "e1/we_ionfire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 30, .ammo_max = 100, .ammo_per_use = 1,
        .initial_ammo = 40, .speed = 1600.0f, .range = 2000.0f, .fire_interval = 0.22f,
        .pellets = 1, .splash_radius = 40.0f,
    },
    [DK_WEAP_C4] = {
        .id = DK_WEAP_C4, .episode = 1, .slot = 2,
        .classname = "weapon_c4", .display_name = "C4 Vizatergo",
        .ammo_classname = "ammo_c4",
        .view_model = "models/e1/w_c4.dkm", .world_model = "models/e1/a_c4.dkm",
        .ammo_model = "models/e1/wa_c4.dkm", .fire_sound = "e1/we_c4fire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 75, .ammo_max = 20, .ammo_per_use = 1,
        .initial_ammo = 8, .speed = 800.0f, .range = 1024.0f, .fire_interval = 0.65f,
        .pellets = 1, .splash_radius = 128.0f,
    },
    [DK_WEAP_SHOTCYCLER] = {
        .id = DK_WEAP_SHOTCYCLER, .episode = 1, .slot = 3,
        .classname = "weapon_shotcycler", .display_name = "Shotcycler-6",
        .ammo_classname = "ammo_shells",
        .view_model = "models/e1/w_shotcycler.dkm", .world_model = "models/e1/a_shot.dkm",
        .ammo_model = "models/e1/wa_shot6.dkm", .fire_sound = "e1/we_shotcyclerfire.wav",
        .fire_mode = DK_FIRE_HITSCAN, .damage = 42, .ammo_max = 100, .ammo_per_use = 1,
        .initial_ammo = 30, .speed = 0.0f, .range = 1200.0f, .fire_interval = 0.35f,
        .pellets = 6, .splash_radius = 0.0f,
    },
    [DK_WEAP_SIDEWINDER] = {
        .id = DK_WEAP_SIDEWINDER, .episode = 1, .slot = 4,
        .classname = "weapon_sidewinder", .display_name = "Sidewinder",
        .ammo_classname = "ammo_rockets",
        .view_model = "models/e1/w_sidewinder.dkm", .world_model = "models/e1/a_swindr.dkm",
        .ammo_model = "models/e1/wa_swindr.dkm", .fire_sound = "e1/we_sidewinderfire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 70, .ammo_max = 50, .ammo_per_use = 1,
        .initial_ammo = 16, .speed = 750.0f, .range = 2000.0f, .fire_interval = 0.55f,
        .pellets = 1, .splash_radius = 120.0f,
    },
    [DK_WEAP_SHOCKWAVE] = {
        .id = DK_WEAP_SHOCKWAVE, .episode = 1, .slot = 5,
        .classname = "weapon_shockwave", .display_name = "Shockwave",
        .ammo_classname = "ammo_shocksphere",
        .view_model = "models/e1/w_shockwave.dkm", .world_model = "models/e1/a_shokwv.dkm",
        .ammo_model = "models/e1/wa_shokwv.dkm", .fire_sound = "e1/we_shockwavefire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 150, .ammo_max = 10, .ammo_per_use = 1,
        .initial_ammo = 4, .speed = 700.0f, .range = 2000.0f, .fire_interval = 0.90f,
        .pellets = 1, .splash_radius = 180.0f,
    },

    /* Episode 2 — Ancient Greece 1200 BC */
    [DK_WEAP_DISCUS] = {
        .id = DK_WEAP_DISCUS, .episode = 2, .slot = 0,
        .classname = "weapon_discus", .display_name = "Discus of Daedalus",
        .ammo_classname = NULL,
        .view_model = "models/e2/w_discus.dkm", .world_model = "models/e2/a_discus.dkm",
        .ammo_model = NULL, .fire_sound = "global/we_swordwhoosha.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 45, .ammo_max = 10, .ammo_per_use = 0,
        .initial_ammo = 1, .speed = 1100.0f, .range = 2000.0f, .fire_interval = 0.50f,
        .pellets = 1, .splash_radius = 0.0f,
    },
    [DK_WEAP_VENOMOUS] = {
        .id = DK_WEAP_VENOMOUS, .episode = 2, .slot = 1,
        .classname = "weapon_venomous", .display_name = "Venomous",
        .ammo_classname = "ammo_venomous",
        .view_model = "models/e2/w_venomous.dkm", .world_model = "models/e2/a_venom.dkm",
        .ammo_model = "models/e2/wa_venom.dkm", .fire_sound = "e2/we_venomfire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 30, .ammo_max = 75, .ammo_per_use = 1,
        .initial_ammo = 20, .speed = 900.0f, .range = 1500.0f, .fire_interval = 0.25f,
        .pellets = 1, .splash_radius = 48.0f,
    },
    [DK_WEAP_SUNFLARE] = {
        .id = DK_WEAP_SUNFLARE, .episode = 2, .slot = 2,
        .classname = "weapon_sunflare", .display_name = "Sunflare",
        .ammo_classname = "ammo_sunflare",
        .view_model = "models/e2/w_sflare.dkm", .world_model = "models/e2/a_sflare.dkm",
        .ammo_model = "models/e2/a_sflare.dkm", .fire_sound = "e2/we_sunflarefire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 65, .ammo_max = 20, .ammo_per_use = 1,
        .initial_ammo = 6, .speed = 700.0f, .range = 1024.0f, .fire_interval = 0.65f,
        .pellets = 1, .splash_radius = 128.0f,
    },
    [DK_WEAP_HAMMER] = {
        .id = DK_WEAP_HAMMER, .episode = 2, .slot = 3,
        .classname = "weapon_hammer", .display_name = "Hammer of Zeus",
        .ammo_classname = NULL,
        .view_model = "models/e2/w_hammer.dkm", .world_model = "models/e2/a_hammer.dkm",
        .ammo_model = NULL, .fire_sound = "global/m_clubhite.wav",
        .fire_mode = DK_FIRE_MELEE, .damage = 140, .ammo_max = 0, .ammo_per_use = 0,
        .initial_ammo = 0, .speed = 0.0f, .range = 110.0f, .fire_interval = 0.75f,
        .pellets = 1, .splash_radius = 96.0f,
    },
    [DK_WEAP_TRIDENT] = {
        .id = DK_WEAP_TRIDENT, .episode = 2, .slot = 4,
        .classname = "weapon_trident", .display_name = "Poseidon's Trident",
        .ammo_classname = "ammo_trident",
        .view_model = "models/e2/w_trident.dkm", .world_model = "models/e2/a_tri.dkm",
        .ammo_model = "models/e2/wa_trident.dkm", .fire_sound = "e2/we_tridentfire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 45, .ammo_max = 100, .ammo_per_use = 1,
        .initial_ammo = 30, .speed = 1600.0f, .range = 2000.0f, .fire_interval = 0.30f,
        .pellets = 1, .splash_radius = 40.0f,
    },
    [DK_WEAP_ZEUS] = {
        .id = DK_WEAP_ZEUS, .episode = 2, .slot = 5,
        .classname = "weapon_zeus", .display_name = "Eye of Zeus",
        .ammo_classname = "ammo_zeus",
        .view_model = "models/e2/w_zeuseye.dkm", .world_model = "models/e2/a_zeus.dkm",
        .ammo_model = "models/e2/wa_zeus.dkm", .fire_sound = "global/we_zapb.wav",
        .fire_mode = DK_FIRE_BEAM, .damage = 240, .ammo_max = 5, .ammo_per_use = 1,
        .initial_ammo = 2, .speed = 0.0f, .range = 1500.0f, .fire_interval = 0.90f,
        .pellets = 1, .splash_radius = 160.0f,
    },

    /* Episode 3 — Dark Ages Norway 995 AD */
    [DK_WEAP_SILVERCLAW] = {
        .id = DK_WEAP_SILVERCLAW, .episode = 3, .slot = 0,
        .classname = "weapon_silverclaw", .display_name = "Silverclaw",
        .ammo_classname = NULL,
        .view_model = "models/e3/w_silverclaw.dkm", .world_model = "models/e3/a_claw.dkm",
        .ammo_model = NULL, .fire_sound = "global/we_swordwhooshb.wav",
        .fire_mode = DK_FIRE_MELEE, .damage = 65, .ammo_max = 0, .ammo_per_use = 0,
        .initial_ammo = 0, .speed = 0.0f, .range = 100.0f, .fire_interval = 0.42f,
        .pellets = 1, .splash_radius = 0.0f,
    },
    [DK_WEAP_BOLTER] = {
        .id = DK_WEAP_BOLTER, .episode = 3, .slot = 1,
        .classname = "weapon_bolter", .display_name = "Bolter",
        .ammo_classname = "ammo_bolts",
        .view_model = "models/e3/w_bolter.dkm", .world_model = "models/e3/a_bolter.dkm",
        .ammo_model = "models/e3/wa_bolt.dkm", .fire_sound = "e3/we_bolterfire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 40, .ammo_max = 100, .ammo_per_use = 1,
        .initial_ammo = 30, .speed = 1800.0f, .range = 3400.0f, .fire_interval = 0.25f,
        .pellets = 1, .splash_radius = 0.0f,
    },
    [DK_WEAP_STAVROS] = {
        .id = DK_WEAP_STAVROS, .episode = 3, .slot = 2,
        .classname = "weapon_stavros", .display_name = "Stavros' Stave",
        .ammo_classname = "ammo_stavros",
        .view_model = "models/e3/w_stavros.dkm", .world_model = "models/e3/a_stav.dkm",
        .ammo_model = "models/e3/wa_stav.dkm", .fire_sound = "e3/we_stavrosfire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 100, .ammo_max = 20, .ammo_per_use = 1,
        .initial_ammo = 6, .speed = 700.0f, .range = 1500.0f, .fire_interval = 0.75f,
        .pellets = 1, .splash_radius = 128.0f,
    },
    [DK_WEAP_BALLISTA] = {
        .id = DK_WEAP_BALLISTA, .episode = 3, .slot = 3,
        .classname = "weapon_ballista", .display_name = "Ballista",
        .ammo_classname = "ammo_ballista",
        .view_model = "models/e3/w_bal.dkm", .world_model = "models/e3/a_bal.dkm",
        .ammo_model = "models/e3/wa_bal.dkm", .fire_sound = "global/we_ballistaflybya.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 90, .ammo_max = 30, .ammo_per_use = 1,
        .initial_ammo = 10, .speed = 1600.0f, .range = 4000.0f, .fire_interval = 0.60f,
        .pellets = 1, .splash_radius = 48.0f,
    },
    [DK_WEAP_WYNDRAX] = {
        .id = DK_WEAP_WYNDRAX, .episode = 3, .slot = 4,
        .classname = "weapon_wyndrax", .display_name = "Wyndrax's Wisp",
        .ammo_classname = "ammo_wisp",
        .view_model = "models/e3/w_wisp.dkm", .world_model = "models/e3/a_wyndrx.dkm",
        .ammo_model = "models/e3/a_wyndrx.dkm", .fire_sound = "global/we_zapa.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 55, .ammo_max = 15, .ammo_per_use = 1,
        .initial_ammo = 5, .speed = 500.0f, .range = 1000.0f, .fire_interval = 0.55f,
        .pellets = 1, .splash_radius = 96.0f,
    },
    [DK_WEAP_NIGHTMARE] = {
        .id = DK_WEAP_NIGHTMARE, .episode = 3, .slot = 5,
        .classname = "weapon_nightmare", .display_name = "Nharre's Nightmare",
        .ammo_classname = "ammo_nightmare",
        .view_model = "models/e3/w_wisp.dkm", .world_model = "models/e3/a_nmare.dkm",
        .ammo_model = "models/e3/a_nmare.dkm", .fire_sound = "global/we_zapb.wav",
        .fire_mode = DK_FIRE_HITSCAN, .damage = 180, .ammo_max = 50, .ammo_per_use = 5,
        .initial_ammo = 15, .speed = 0.0f, .range = 2000.0f, .fire_interval = 0.85f,
        .pellets = 1, .splash_radius = 128.0f,
    },

    /* Episode 4 — Alcatraz 2030 AD */
    [DK_WEAP_GLOCK] = {
        .id = DK_WEAP_GLOCK, .episode = 4, .slot = 0,
        .classname = "weapon_glock", .display_name = "Glock 2020",
        .ammo_classname = "ammo_bullets",
        .view_model = "models/e4/w_glock.dkm", .world_model = "models/e4/a_glock.dkm",
        .ammo_model = "models/e4/wa_glock.dkm", .fire_sound = "e4/we_glockfire.wav",
        .fire_mode = DK_FIRE_HITSCAN, .damage = 30, .ammo_max = 50, .ammo_per_use = 1,
        .initial_ammo = 20, .speed = 0.0f, .range = 2000.0f, .fire_interval = 0.25f,
        .pellets = 1, .splash_radius = 0.0f,
    },
    [DK_WEAP_SLUGGER] = {
        .id = DK_WEAP_SLUGGER, .episode = 4, .slot = 1,
        .classname = "weapon_slugger", .display_name = "Slugger",
        .ammo_classname = "ammo_slugger",
        .view_model = "models/e4/w_slugger.dkm", .world_model = "models/e4/a_slugger.dkm",
        .ammo_model = "models/e4/wa_slugger.dkm", .fire_sound = "e4/we_sluggerfire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 85, .ammo_max = 50, .ammo_per_use = 1,
        .initial_ammo = 15, .speed = 900.0f, .range = 1600.0f, .fire_interval = 0.55f,
        .pellets = 1, .splash_radius = 96.0f,
    },
    [DK_WEAP_KINETICORE] = {
        .id = DK_WEAP_KINETICORE, .episode = 4, .slot = 2,
        .classname = "weapon_kineticore", .display_name = "Kineticore",
        .ammo_classname = "ammo_kineticore",
        .view_model = "models/e4/w_kineticore.dkm", .world_model = "models/e4/a_kineticore.dkm",
        .ammo_model = "models/e4/wa_kcore.dkm", .fire_sound = "e4/we_kcorefire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 22, .ammo_max = 200, .ammo_per_use = 1,
        .initial_ammo = 50, .speed = 1250.0f, .range = 1875.0f, .fire_interval = 0.14f,
        .pellets = 1, .splash_radius = 0.0f,
    },
    [DK_WEAP_RIPGUN] = {
        .id = DK_WEAP_RIPGUN, .episode = 4, .slot = 3,
        .classname = "weapon_ripgun", .display_name = "Ripgun",
        .ammo_classname = "ammo_ripgun",
        .view_model = "models/e4/w_ripgun.dkm", .world_model = "models/e4/a_ripgun.dkm",
        .ammo_model = "models/e4/wa_ripgun.dkm", .fire_sound = "e4/we_ripgunfire.wav",
        .fire_mode = DK_FIRE_HITSCAN, .damage = 18, .ammo_max = 200, .ammo_per_use = 1,
        .initial_ammo = 40, .speed = 0.0f, .range = 2000.0f, .fire_interval = 0.12f,
        .pellets = 1, .splash_radius = 0.0f,
    },
    [DK_WEAP_NOVABEAM] = {
        .id = DK_WEAP_NOVABEAM, .episode = 4, .slot = 4,
        .classname = "weapon_novabeam", .display_name = "Novabeam",
        .ammo_classname = "ammo_novabeam",
        .view_model = "models/e4/w_novabeam.dkm", .world_model = "models/e4/a_novabeam.dkm",
        .ammo_model = "models/e4/wa_nova.dkm", .fire_sound = "e4/we_novafire.wav",
        .fire_mode = DK_FIRE_BEAM, .damage = 45, .ammo_max = 300, .ammo_per_use = 2,
        .initial_ammo = 100, .speed = 0.0f, .range = 2000.0f, .fire_interval = 0.15f,
        .pellets = 1, .splash_radius = 0.0f,
    },
    [DK_WEAP_METAMASER] = {
        .id = DK_WEAP_METAMASER, .episode = 4, .slot = 5,
        .classname = "weapon_metamaser", .display_name = "Metamaser",
        .ammo_classname = "ammo_metamaser",
        .view_model = "models/e4/w_metamaser.dkm", .world_model = "models/e4/a_metamaser.dkm",
        .ammo_model = "models/e4/wa_meta.dkm", .fire_sound = "e4/we_metafire.wav",
        .fire_mode = DK_FIRE_PROJECTILE, .damage = 120, .ammo_max = 10, .ammo_per_use = 1,
        .initial_ammo = 3, .speed = 900.0f, .range = 1500.0f, .fire_interval = 0.85f,
        .pellets = 1, .splash_radius = 160.0f,
    },

    /* Universal — The Daikatana */
    [DK_WEAP_DAIKATANA] = {
        .id = DK_WEAP_DAIKATANA, .episode = 0, .slot = 6,
        .classname = "weapon_daikatana", .display_name = "Daikatana",
        .ammo_classname = NULL,
        .view_model = "models/global/w_daikatana.dkm", .world_model = "models/global/a_daikatana.dkm",
        .ammo_model = NULL, .fire_sound = "global/we_swordwhoosha.wav",
        .fire_mode = DK_FIRE_MELEE, .damage = 75, .ammo_max = 0, .ammo_per_use = 0,
        .initial_ammo = 0, .speed = 0.0f, .range = 104.0f, .fire_interval = 0.36f,
        .pellets = 1, .splash_radius = 0.0f,
    },
};

const dk_weapon_static_t *DK_GetStaticWeaponInfo(int id)
{
    if (id < 0 || id >= DK_WEAP_COUNT)
        return &dk_static_weapons[DK_WEAP_NONE];
    return &dk_static_weapons[id];
}

int DK_FindWeaponByClassname(const char *classname)
{
    if (!classname || !*classname)
        return DK_WEAP_NONE;
    for (int i = 1; i < DK_WEAP_COUNT; i++) {
        if (!Q_stricmp(dk_static_weapons[i].classname, classname))
            return i;
    }
    return DK_WEAP_NONE;
}

int DK_FindWeaponByAmmoClassname(const char *ammo_classname)
{
    if (!ammo_classname || !*ammo_classname)
        return DK_WEAP_NONE;
    for (int i = 1; i < DK_WEAP_COUNT; i++) {
        if (dk_static_weapons[i].ammo_classname &&
            !Q_stricmp(dk_static_weapons[i].ammo_classname, ammo_classname))
            return i;
    }
    return DK_WEAP_NONE;
}

int DK_FindWeaponForEpisodeSlot(int episode, int slot)
{
    if (slot == 6)
        return DK_WEAP_DAIKATANA;
    if (episode < 1 || episode > 4)
        episode = 1;
    for (int i = 1; i < DK_WEAP_COUNT; i++) {
        if (dk_static_weapons[i].episode == episode &&
            dk_static_weapons[i].slot == slot)
            return i;
    }
    return DK_WEAP_NONE;
}

void DK_NormalizeAssetPath(char *dst, size_t dst_size, const char *src)
{
    if (!dst || !dst_size)
        return;
    dst[0] = '\0';
    if (!src)
        return;

    while (*src && (unsigned char)*src <= ' ')
        src++;

    size_t out = 0;
    while (*src && out + 1 < dst_size) {
        char c = *src++;
        if (c == '\\')
            c = '/';
        dst[out++] = c;
    }
    while (out > 0 && (unsigned char)dst[out - 1] <= ' ')
        out--;
    dst[out] = '\0';
}

int DK_SafeSoundIndex(const char *path)
{
    if (!path || !*path)
        return 0;

    char norm[MAX_QPATH];
    DK_NormalizeAssetPath(norm, sizeof(norm), path);
    if (!norm[0])
        return 0;

    const char *rel = norm;
    if (!Q_stricmpn(rel, "sounds/", 7))
        rel += 7;
    if (!rel[0])
        return 0;

    char full[MAX_QPATH];
    if (Q_snprintf(full, sizeof(full), "sounds/%s", rel) >= sizeof(full))
        return 0;
    if (!FS_FileExists(full))
        return 0;

    return dk_gi.soundindex(rel);
}

int DK_SafeModelIndex(const char *path)
{
    if (!path || !*path)
        return 0;
    if (path[0] == '*')
        return dk_gi.modelindex(path);

    char norm[MAX_QPATH];
    DK_NormalizeAssetPath(norm, sizeof(norm), path);
    if (!norm[0] || !FS_FileExists(norm))
        return 0;

    return dk_gi.modelindex(norm);
}

static char *DK_LoadDecodedVscOrText(const char *path)
{
    void *raw = NULL;
    int len = FS_LoadFile(path, &raw);
    if (!raw || len <= 0) {
        if (raw)
            FS_FreeFile(raw);
        return NULL;
    }

    char *text = NULL;
    size_t text_len = 0;
    bool ok = DK_DecodeVSC((const byte *)raw, (size_t)len, &text, &text_len);
    FS_FreeFile(raw);
    if (!ok || !text) {
        free(text);
        return NULL;
    }
    return text;
}

static void DK_LoadWeaponsVsc(void)
{
    for (int i = 0; i < DK_WEAP_COUNT; i++) {
        dk_weapon_runtime_t *w = &dk_game.weapons[i];
        w->info = dk_static_weapons[i];
        w->ammo_max = w->info.ammo_max;
        w->ammo_per_use = w->info.ammo_per_use;
        w->initial_ammo = w->info.initial_ammo;
        w->damage = w->info.damage;
        w->speed = w->info.speed;
        w->range = w->info.range;
        w->lifetime = 6.0f;
    }

    char *text = DK_LoadDecodedVscOrText("weapons.vsc");
    if (!text)
        return;

    char *p = text;
    while (*p) {
        char *eol = strpbrk(p, "\r\n");
        if (eol)
            *eol++ = '\0';
        while (eol && (*eol == '\r' || *eol == '\n'))
            eol++;

        if (*p && *p != ',' && *p != ';' && *p != '#') {
            char *fields[24];
            int nf = DK_SplitCsvLine(p, fields, q_countof(fields));
            if (nf >= 10 && fields[0][0]) {
                int id = DK_FindWeaponByClassname(fields[0]);
                if (id > DK_WEAP_NONE && id < DK_WEAP_COUNT) {
                    dk_weapon_runtime_t *w = &dk_game.weapons[id];
                    int amax = atoi(fields[2]);
                    int aper = atoi(fields[3]);
                    int ainit = atoi(fields[5]);
                    float spd = (float)atof(fields[6]);
                    float rng = (float)atof(fields[7]);
                    int dmg = atoi(fields[8]);
                    float life = (float)atof(fields[9]);
                    if (amax > 0) w->ammo_max = amax;
                    if (aper >= 0 && w->info.ammo_classname) w->ammo_per_use = max(1, aper);
                    if (ainit > 0) w->initial_ammo = ainit;
                    if (spd > 0.0f) w->speed = spd;
                    if (rng > 0.0f) w->range = rng;
                    if (dmg > 0) w->damage = dmg;
                    if (life > 0.1f) w->lifetime = life;
                }
            }
        }

        if (!eol)
            break;
        p = eol;
    }

    free(text);
}

static bool DK_IsFlyingMonsterClass(const char *classname)
{
    return Q_stristr(classname, "skeet") != NULL ||
           Q_stristr(classname, "bat") != NULL ||
           Q_stristr(classname, "harpy") != NULL ||
           Q_stristr(classname, "griffon") != NULL ||
           Q_stristr(classname, "dragon") != NULL ||
           Q_stristr(classname, "wisp") != NULL ||
           Q_stristr(classname, "fly") != NULL ||
           Q_stristr(classname, "copter") != NULL ||
           Q_stristr(classname, "drone") != NULL ||
           Q_stristr(classname, "cambot") != NULL;
}

static void DK_LoadAIDataVsc(void)
{
    dk_game.num_ai_defs = 0;

    char *text = DK_LoadDecodedVscOrText("aidata.vsc");
    if (!text)
        return;

    char *p = text;
    while (*p && dk_game.num_ai_defs < DK_MAX_AI_DEFS) {
        char *eol = strpbrk(p, "\r\n");
        if (eol)
            *eol++ = '\0';
        while (eol && (*eol == '\r' || *eol == '\n'))
            eol++;

        if (*p && *p != ',' && *p != ';' && *p != '#') {
            char *fields[32];
            int nf = DK_SplitCsvLine(p, fields, q_countof(fields));
            if (nf >= 15 && fields[0][0] && fields[1][0]) {
                dk_ai_def_t *def = &dk_game.ai_defs[dk_game.num_ai_defs++];
                memset(def, 0, sizeof(*def));
                Q_strlcpy(def->classname, fields[0], sizeof(def->classname));
                DK_NormalizeAssetPath(def->model_path, sizeof(def->model_path), fields[1]);
                def->health = max(15, atoi(fields[3]));
                def->mins[0] = (float)atof(fields[8]);
                def->mins[1] = (float)atof(fields[9]);
                def->mins[2] = (float)atof(fields[10]);
                def->maxs[0] = (float)atof(fields[11]);
                def->maxs[1] = (float)atof(fields[12]);
                def->maxs[2] = (float)atof(fields[13]);
                if (def->maxs[0] <= def->mins[0] || def->maxs[1] <= def->mins[1] || def->maxs[2] <= def->mins[2]) {
                    VectorSet(def->mins, -16.0f, -16.0f, -24.0f);
                    VectorSet(def->maxs,  16.0f,  16.0f,  32.0f);
                }
                def->scale = (float)atof(fields[14]);
                if (def->scale <= 0.05f || def->scale > 8.0f)
                    def->scale = 1.0f;

                def->attack_dist = (nf > 16 && atof(fields[16]) > 16.0) ? (float)atof(fields[16]) : 96.0f;
                def->walk_speed  = (nf > 19 && atof(fields[19]) > 10.0) ? (float)atof(fields[19]) : 110.0f;
                def->run_speed   = (nf > 18 && atof(fields[18]) > 10.0) ? (float)atof(fields[18]) : 190.0f;
                if (def->run_speed > 320.0f)
                    def->run_speed = 320.0f;
                if (def->walk_speed > 240.0f)
                    def->walk_speed = 240.0f;

                def->flying = DK_IsFlyingMonsterClass(def->classname);
                def->sidekick = !Q_stricmp(def->classname, "superfly") ||
                                !Q_stricmp(def->classname, "mikiko") ||
                                !Q_stricmp(def->classname, "mikikofly");
            }
        }

        if (!eol)
            break;
        p = eol;
    }

    free(text);

    /* Attach sight sounds from monstersounds.vsc */
    char *snd_text = DK_LoadDecodedVscOrText("monstersounds.vsc");
    if (!snd_text)
        return;

    p = snd_text;
    while (*p) {
        char *eol = strpbrk(p, "\r\n");
        if (eol)
            *eol++ = '\0';
        while (eol && (*eol == '\r' || *eol == '\n'))
            eol++;

        if (*p && *p != ',' && *p != ';' && *p != '#') {
            char *fields[8];
            int nf = DK_SplitCsvLine(p, fields, q_countof(fields));
            if (nf >= 2 && fields[0][0] && fields[1][0]) {
                for (int i = 0; i < dk_game.num_ai_defs; i++) {
                    if (!Q_stricmp(dk_game.ai_defs[i].classname, fields[0])) {
                        DK_NormalizeAssetPath(dk_game.ai_defs[i].sight_sound,
                                              sizeof(dk_game.ai_defs[i].sight_sound),
                                              fields[1]);
                        break;
                    }
                }
            }
        }

        if (!eol)
            break;
        p = eol;
    }

    free(snd_text);
}

static void DK_LoadDecoCsvEpisode(int episode)
{
    char path[MAX_QPATH];
    Q_snprintf(path, sizeof(path), "models/e%d/e%ddecoinfo.csv", episode, episode);

    char *text = DK_LoadDecodedVscOrText(path);
    if (!text)
        return;

    char *p = text;
    while (*p && dk_game.num_deco_defs < DK_MAX_DECO_DEFS) {
        char *eol = strpbrk(p, "\r\n");
        if (eol)
            *eol++ = '\0';
        while (eol && (*eol == '\r' || *eol == '\n'))
            eol++;

        if (*p && *p != ';' && *p != '#' && *p != ',') {
            char *fields[20];
            int nf = DK_SplitCsvLine(p, fields, q_countof(fields));
            if (nf >= 13 && fields[0][0] && fields[1][0]) {
                dk_deco_def_t *d = &dk_game.deco_defs[dk_game.num_deco_defs++];
                memset(d, 0, sizeof(*d));
                d->episode = episode;
                Q_strlcpy(d->name, fields[0], sizeof(d->name));
                DK_NormalizeAssetPath(d->model_path, sizeof(d->model_path), fields[1]);
                d->solid_bbox = Q_stricmp(fields[3], "not") != 0;
                d->exploding = atoi(fields[5]) != 0;
                d->hitpoints = atoi(fields[6]);
                d->mins[0] = (float)atof(fields[7]);
                d->mins[1] = (float)atof(fields[8]);
                d->mins[2] = (float)atof(fields[9]);
                d->maxs[0] = (float)atof(fields[10]);
                d->maxs[1] = (float)atof(fields[11]);
                d->maxs[2] = (float)atof(fields[12]);
                if (d->maxs[0] <= d->mins[0] || d->maxs[1] <= d->mins[1] || d->maxs[2] <= d->mins[2]) {
                    VectorSet(d->mins, -12.0f, -12.0f, -12.0f);
                    VectorSet(d->maxs,  12.0f,  12.0f,  12.0f);
                }
                if (nf >= 16 && atoi(fields[14]) > 0 && strchr(fields[15], '~')) {
                    const char *tilde = strchr(fields[15], '~');
                    d->anim_start = atoi(fields[15]);
                    d->anim_end = atoi(tilde + 1);
                    if (d->anim_end < d->anim_start)
                        d->anim_end = d->anim_start;
                }
            }
        }

        if (!eol)
            break;
        p = eol;
    }

    free(text);
}

static void DK_LoadMapNamesVsc(void)
{
    dk_game.num_mapnames = 0;

    char *text = DK_LoadDecodedVscOrText("mapnames.vsc");
    if (!text)
        return;

    char *p = text;
    while (*p && dk_game.num_mapnames < DK_MAX_MAPNAMES) {
        char *eol = strpbrk(p, "\r\n");
        if (eol)
            *eol++ = '\0';
        while (eol && (*eol == '\r' || *eol == '\n'))
            eol++;

        if (*p && *p != ';' && *p != '#' && *p != ',') {
            char *fields[4];
            int nf = DK_SplitCsvLine(p, fields, q_countof(fields));
            if (nf >= 2 && fields[0][0] && fields[1][0]) {
                dk_mapname_def_t *m = &dk_game.mapnames[dk_game.num_mapnames++];
                Q_strlcpy(m->map, fields[0], sizeof(m->map));
                Q_strlcpy(m->title, fields[1], sizeof(m->title));
            }
        }

        if (!eol)
            break;
        p = eol;
    }

    free(text);
}

void DK_LoadTables(void)
{
    DK_LoadWeaponsVsc();
    DK_LoadAIDataVsc();
    dk_game.num_deco_defs = 0;
    for (int ep = 1; ep <= 4; ep++)
        DK_LoadDecoCsvEpisode(ep);
    DK_LoadMapNamesVsc();
    dk_game.num_seq_cache = 0;

    Com_DPrintf("Daikatana runtime tables loaded: %d AI defs, %d deco defs, %d map titles\n",
                dk_game.num_ai_defs, dk_game.num_deco_defs, dk_game.num_mapnames);
}

void DK_FreeTables(void)
{
    dk_game.num_ai_defs = 0;
    dk_game.num_deco_defs = 0;
    dk_game.num_mapnames = 0;
    dk_game.num_seq_cache = 0;
}

const dk_ai_def_t *DK_FindAIDef(const char *classname)
{
    if (!classname || !*classname)
        return NULL;
    for (int i = 0; i < dk_game.num_ai_defs; i++) {
        if (!Q_stricmp(dk_game.ai_defs[i].classname, classname))
            return &dk_game.ai_defs[i];
    }
    return NULL;
}

const dk_deco_def_t *DK_FindDecoDef(int episode, const char *modelname)
{
    if (!modelname || !*modelname)
        return NULL;

    for (int i = 0; i < dk_game.num_deco_defs; i++) {
        if (dk_game.deco_defs[i].episode == episode &&
            !Q_stricmp(dk_game.deco_defs[i].name, modelname))
            return &dk_game.deco_defs[i];
    }
    for (int i = 0; i < dk_game.num_deco_defs; i++) {
        if (!Q_stricmp(dk_game.deco_defs[i].name, modelname))
            return &dk_game.deco_defs[i];
    }
    return NULL;
}

const char *DK_FindMapTitle(const char *mapname)
{
    if (!mapname || !*mapname)
        return NULL;
    for (int i = 0; i < dk_game.num_mapnames; i++) {
        if (!Q_stricmp(dk_game.mapnames[i].map, mapname))
            return dk_game.mapnames[i].title;
    }
    return NULL;
}

static dk_seq_range_t DK_QuerySeq(const byte *raw, size_t len, const char *name,
                                  const char *alt1, const char *alt2, int max_frame)
{
    dk_seq_range_t r = { 0, 0 };
    if (DKM_FindSequenceInBuffer(raw, len, name, &r.start, &r.end))
        return r;
    if (alt1 && DKM_FindSequenceInBuffer(raw, len, alt1, &r.start, &r.end))
        return r;
    if (alt2 && DKM_FindSequenceInBuffer(raw, len, alt2, &r.start, &r.end))
        return r;
    r.start = 0;
    r.end = max_frame > 0 ? min(max_frame, 0) : 0;
    return r;
}

const dk_model_seqs_t *DK_GetModelSeqs(const char *model_path)
{
    if (!model_path || !*model_path)
        return NULL;

    char norm[MAX_QPATH];
    DK_NormalizeAssetPath(norm, sizeof(norm), model_path);
    if (!norm[0])
        return NULL;

    for (int i = 0; i < dk_game.num_seq_cache; i++) {
        if (!Q_stricmp(dk_game.seq_cache[i].model_path, norm))
            return &dk_game.seq_cache[i];
    }

    if (dk_game.num_seq_cache >= DK_MAX_SEQ_CACHE)
        return NULL;

    void *raw = NULL;
    int len = FS_LoadFile(norm, &raw);
    if (!raw || len < (int)DKM_HEADER_SIZE_MIN) {
        if (raw)
            FS_FreeFile(raw);
        return NULL;
    }

    const byte *b = (const byte *)raw;
    uint32_t magic = RL32(b + 0);
    uint32_t ver = RL32(b + 4);
    if (magic != DKM_IDENT || (ver != 1u && ver != 2u)) {
        FS_FreeFile(raw);
        return NULL;
    }

    dk_model_seqs_t *s = &dk_game.seq_cache[dk_game.num_seq_cache++];
    memset(s, 0, sizeof(*s));
    Q_strlcpy(s->model_path, norm, sizeof(s->model_path));

    int num_frames = (int)RL32(b + 44);
    if (num_frames < 1)
        num_frames = 1;
    else if (num_frames > DKM_MAX_FRAMES)
        num_frames = DKM_MAX_FRAMES;
    s->num_frames = num_frames;
    int max_f = num_frames - 1;

    s->amba   = DK_QuerySeq(b, (size_t)len, "amba", "ambb", "stand", max_f);
    s->walka  = DK_QuerySeq(b, (size_t)len, "walka", "runa", "amba", max_f);
    s->runa   = DK_QuerySeq(b, (size_t)len, "runa", "walka", "amba", max_f);
    s->ataka  = DK_QuerySeq(b, (size_t)len, "ataka", "atakb", "shoota", max_f);
    s->hita   = DK_QuerySeq(b, (size_t)len, "hita", "hitb", "amba", max_f);
    s->diea   = DK_QuerySeq(b, (size_t)len, "diea", "dieb", "death", max_f);
    s->ready  = DK_QuerySeq(b, (size_t)len, "ready", "amba", "stand", max_f);
    s->away   = DK_QuerySeq(b, (size_t)len, "away", "amba", "stand", max_f);
    s->shoota = DK_QuerySeq(b, (size_t)len, "shoota", "ataka", "shootb", max_f);
    s->stand  = DK_QuerySeq(b, (size_t)len, "stand", "amba", "ready", max_f);

    FS_FreeFile(raw);
    return s;
}
