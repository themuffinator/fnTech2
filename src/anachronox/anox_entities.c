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

#include "anox_local.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void anox_load_gdb_file(const char *vpath)
{
    void *data = NULL;
    int len = FS_LoadFile(vpath, &data);
    if (len > 0 && data) {
        Anox_ParseGdb((const char *)data, (size_t)len, &anox_level.gdb_table);
        FS_FreeFile(data);
    }
}

void Anox_LoadStaticTables(void)
{
    if (anox_level.assets_loaded)
        return;

    void *data = NULL;
    int len = FS_LoadFile("models/entity.dat", &data);
    if (len > 0 && data) {
        Anox_ParseEntityTable((const char *)data, (size_t)len, &anox_level.entity_table);
        FS_FreeFile(data);
        Com_DPrintf("Anachronox: loaded %zu entity definitions from models/entity.dat\n",
                    anox_level.entity_table.count);
    }

    data = NULL;
    len = FS_LoadFile("textures/textureinfo.dat", &data);
    if (len > 0 && data) {
        Anox_ParseTextureInfo((const char *)data, (size_t)len, &anox_level.texinfo_table);
        FS_FreeFile(data);
    }

    /* Load canonical RPG database files from OBJECTS.dat (objects/<name>.gdb). */
    static const char *const core_gdbs[] = {
        "objects/playerparty.gdb",
        "objects/weapon.gdb",
        "objects/mystech.gdb",
        "objects/item.gdb",
        "objects/battleskills.gdb"
    };
    for (size_t i = 0; i < q_countof(core_gdbs); i++)
        anox_load_gdb_file(core_gdbs[i]);

    /* Also scan objects/monsters/<name>.gdb and objects/<name>.gdb dynamically. */
    int num_files = 0;
    void **files = FS_ListFiles("objects", ".gdb", FS_SEARCH_RECURSIVE | FS_SEARCH_BYFILTER, &num_files);
    if (files) {
        for (int i = 0; i < num_files; i++) {
            const char *rel = (const char *)files[i];
            if (!rel || !*rel)
                continue;
            char vpath[MAX_QPATH];
            if (Q_snprintf(vpath, sizeof(vpath), "objects/%s", rel) < sizeof(vpath)) {
                bool dup = false;
                for (size_t c = 0; c < q_countof(core_gdbs); c++) {
                    if (!Q_stricmp(vpath, core_gdbs[c])) {
                        dup = true;
                        break;
                    }
                }
                if (!dup)
                    anox_load_gdb_file(vpath);
            }
        }
        FS_FreeList(files);
    }

    Com_DPrintf("Anachronox: loaded %zu RPG database records (.gdb)\n",
                anox_level.gdb_table.count);
    anox_level.assets_loaded = true;
}

void Anox_FreeStaticTables(void)
{
    Anox_FreeEntityTable(&anox_level.entity_table);
    Anox_FreeTextureInfo(&anox_level.texinfo_table);
    Anox_FreeGdb(&anox_level.gdb_table);
    anox_level.assets_loaded = false;
}

void Anox_FreeMapTables(void)
{
    Anox_FreeApe(&anox_level.ape_data);
    memset(&anox_level.bed_arena, 0, sizeof(anox_level.bed_arena));
}

void Anox_LoadMapTables(const char *mapname)
{
    Anox_FreeMapTables();
    if (!mapname || !*mapname)
        return;

    /* Load matching gameflow/<map>.ape (plus global gameflow/global.ape if present). */
    char vpath[MAX_QPATH];
    void *data = NULL;
    int len = 0;

    if (Q_snprintf(vpath, sizeof(vpath), "gameflow/%s.ape", mapname) < sizeof(vpath)) {
        len = FS_LoadFile(vpath, &data);
        if (len > 0 && data) {
            Anox_ParseApe((const byte *)data, (size_t)len, &anox_level.ape_data);
            FS_FreeFile(data);
        }
    }

    /* Try loading first battle arena .bed for this map if present. */
    char bed_dir[MAX_QPATH];
    if (Q_snprintf(bed_dir, sizeof(bed_dir), "battle/%s", mapname) < sizeof(bed_dir)) {
        int count = 0;
        void **beds = FS_ListFiles(bed_dir, ".bed", FS_SEARCH_BYFILTER, &count);
        if (beds) {
            if (count > 0 && beds[0]) {
                char bed_path[MAX_QPATH];
                if (Q_snprintf(bed_path, sizeof(bed_path), "%s/%s", bed_dir, (const char *)beds[0]) < sizeof(bed_path)) {
                    data = NULL;
                    len = FS_LoadFile(bed_path, &data);
                    if (len > 0 && data) {
                        Anox_ParseBed((const char *)data, (size_t)len, &anox_level.bed_arena);
                        FS_FreeFile(data);
                    }
                }
            }
            FS_FreeList(beds);
        }
    }

    Com_DPrintf("Anachronox: map '%s' -> %zu APE dialogue records, music='%s', bed_radius=%.0f\n",
                mapname, anox_level.ape_data.num_dialogues,
                anox_level.ape_data.level_music, anox_level.bed_arena.radius);
}

void Anox_NormalizeSoundPath(const char *raw, char *out, size_t out_sz)
{
    if (!out || !out_sz)
        return;
    out[0] = '\0';
    if (!raw || !*raw)
        return;

    while (*raw && (*raw == ' ' || *raw == '\t' || *raw == '\\' || *raw == '/'))
        raw++;

    size_t j = 0;
    for (size_t i = 0; raw[i] && raw[i] != ';' && raw[i] != ',' && j + 1 < out_sz; i++) {
        char c = raw[i];
        if (c == '\\')
            c = '/';
        if (c == '/' && j > 0 && out[j - 1] == '/')
            continue;
        out[j++] = c;
    }
    while (j > 0 && (out[j - 1] == ' ' || out[j - 1] == '\t'))
        j--;
    out[j] = '\0';

    if (!Q_stricmpn(out, "sound/", 6)) {
        memmove(out, out + 6, strlen(out + 6) + 1);
    }
}

static int anox_register_existing_sound(const char *raw_path)
{
    char norm[MAX_QPATH];
    Anox_NormalizeSoundPath(raw_path, norm, sizeof(norm));
    if (!norm[0])
        return 0;

    char check[MAX_QPATH];
    if (Q_snprintf(check, sizeof(check), "sound/%s", norm) >= sizeof(check))
        return 0;
    if (!FS_FileExists(check))
        return 0;

    return anox_gi.soundindex(norm);
}

static int anox_pick_first_existing_sound(const char *const *candidates, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        int idx = anox_register_existing_sound(candidates[i]);
        if (idx > 0)
            return idx;
    }
    return 0;
}

void Anox_FormatDisplayName(const char *classname, const char *desc, char *out, size_t out_sz)
{
    if (!out || !out_sz)
        return;
    out[0] = '\0';

    if (desc && *desc && Q_stricmp(desc, "none") != 0 && Q_stricmp(desc, "null") != 0) {
        Q_strlcpy(out, desc, out_sz);
        return;
    }

    if (!classname || !*classname) {
        Q_strlcpy(out, "Object", out_sz);
        return;
    }

    /* Friendly curated names for canonical Anachronox characters & enemies. */
    if (!Q_stricmp(classname, "character_boots"))         { Q_strlcpy(out, "Sylvester 'Boots' Bucelli", out_sz); return; }
    if (!Q_stricmp(classname, "character_pal"))           { Q_strlcpy(out, "PAL-18", out_sz); return; }
    if (!Q_stricmp(classname, "character_stiletto"))      { Q_strlcpy(out, "Stiletto Anyway", out_sz); return; }
    if (!Q_stricmp(classname, "character_grumpos"))       { Q_strlcpy(out, "Grumpos Matavastros", out_sz); return; }
    if (!Q_stricmp(classname, "character_rho"))           { Q_strlcpy(out, "Dr. Rho Bowman", out_sz); return; }
    if (!Q_stricmp(classname, "character_democratus"))    { Q_strlcpy(out, "Democratus", out_sz); return; }
    if (!Q_stricmp(classname, "character_paco"))          { Q_strlcpy(out, "Paco 'El Puno' Estrella", out_sz); return; }
    if (!Q_stricmp(classname, "monster_golem"))           { Q_strlcpy(out, "Granite Golem", out_sz); return; }
    if (!Q_stricmp(classname, "monster_fire_salamander")) { Q_strlcpy(out, "Fire Salamander", out_sz); return; }
    if (!Q_stricmp(classname, "monster_fcrawler"))        { Q_strlcpy(out, "Flame Crawler", out_sz); return; }
    if (!Q_stricmp(classname, "npc_timeminder"))          { Q_strlcpy(out, "TimeMinder", out_sz); return; }
    if (!Q_stricmpn(classname, "npc_wm", 6))              { Q_strlcpy(out, "Whitendon Townsfolk", out_sz); return; }
    if (!Q_stricmpn(classname, "npc_wf", 6))              { Q_strlcpy(out, "Whitendon Villager", out_sz); return; }
    if (!Q_stricmpn(classname, "npc_dm", 6))              { Q_strlcpy(out, "Whitendon Elder", out_sz); return; }

    /* Strip common prefixes (ob_, npc_, monster_, character_, get_, intro_) */
    const char *src = classname;
    if (!Q_stricmpn(src, "monster_", 8))        src += 8;
    else if (!Q_stricmpn(src, "character_", 10)) src += 10;
    else if (!Q_stricmpn(src, "npc_", 4))       src += 4;
    else if (!Q_stricmpn(src, "ob_", 3))        src += 3;
    else if (!Q_stricmpn(src, "get_", 4))       src += 4;
    else if (!Q_stricmpn(src, "intro_", 6))     src += 6;

    size_t j = 0;
    bool cap = true;
    for (size_t i = 0; src[i] && j + 1 < out_sz; i++) {
        char c = src[i];
        if (c == '_') {
            out[j++] = ' ';
            cap = true;
        } else {
            out[j++] = cap ? (char)toupper((unsigned char)c) : c;
            cap = false;
        }
    }
    out[j] = '\0';
}

#define ANOX_ANIM_CACHE_SIZE 512u /* power of two */
typedef struct {
    char               path[MAX_QPATH];
    anox_anim_ranges_t anim;
    bool               used;
} anox_anim_cache_entry_t;

static anox_anim_cache_entry_t anox_anim_cache[ANOX_ANIM_CACHE_SIZE];
static uint64_t                anox_anim_cache_fs_gen;
static uint32_t                anox_alloc_hint;

static uint32_t anox_anim_hash_path(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (unsigned char)tolower((unsigned char)*s);
        h *= 16777619u;
    }
    return h;
}

static void anox_scan_model_anim(const char *mpath, anox_anim_ranges_t *out)
{
    memset(out, 0, sizeof(*out));
    out->total_frames = 1;
    out->idle_count = 1;
    out->walk_count = 1;
    out->run_count = 1;
    out->attack_count = 1;

    if (!mpath || !*mpath)
        return;

    uint64_t fs_gen = FS_GetGeneration();
    if (anox_anim_cache_fs_gen != fs_gen) {
        memset(anox_anim_cache, 0, sizeof(anox_anim_cache));
        anox_anim_cache_fs_gen = fs_gen;
    }

    const uint32_t mask = ANOX_ANIM_CACHE_SIZE - 1u;
    uint32_t slot = anox_anim_hash_path(mpath) & mask;
    uint32_t free_slot = UINT32_MAX;
    for (uint32_t probe = 0; probe < ANOX_ANIM_CACHE_SIZE; probe++) {
        uint32_t idx = (slot + probe) & mask;
        if (!anox_anim_cache[idx].used) {
            free_slot = idx;
            break;
        }
        if (!Q_stricmp(anox_anim_cache[idx].path, mpath)) {
            *out = anox_anim_cache[idx].anim;
            return;
        }
    }

    void *raw = NULL;
    int len = FS_LoadFile(mpath, &raw);
    if (len >= 4 && raw) {
        uint32_t ident = LittleLong(*(const uint32_t *)raw);
        if (ident == ANOX_MDA_IDENT) {
            anox_mda_desc_t desc;
            bool parsed = Anox_ParseMDA((const char *)raw, (size_t)len, &desc);
            FS_FreeFile(raw);
            if (parsed && desc.basemodel[0]) {
                char md2p[MAX_QPATH];
                Q_strlcpy(md2p, desc.basemodel, sizeof(md2p));
                if (!FS_FileExists(md2p) && Q_stricmpn(md2p, "models/", 7) != 0) {
                    Q_snprintf(md2p, sizeof(md2p), "models/%s", desc.basemodel);
                }
                void *md2_raw = NULL;
                int md2_len = FS_LoadFile(md2p, &md2_raw);
                if (md2_len > 0 && md2_raw) {
                    Anox_ScanMD2AnimRanges(md2_raw, (size_t)md2_len, out);
                    FS_FreeFile(md2_raw);
                }
            }
        } else {
            Anox_ScanMD2AnimRanges(raw, (size_t)len, out);
            FS_FreeFile(raw);
        }
    } else if (raw) {
        FS_FreeFile(raw);
    }

    if (free_slot != UINT32_MAX) {
        Q_strlcpy(anox_anim_cache[free_slot].path, mpath, sizeof(anox_anim_cache[free_slot].path));
        anox_anim_cache[free_slot].anim = *out;
        anox_anim_cache[free_slot].used = true;
    }
}

anox_edict_t *Anox_SpawnEdict(void)
{
    uint32_t first = (uint32_t)anox_maxclients + 1u;
    uint32_t start = anox_alloc_hint;
    if (start < first || start >= anox_ge.max_edicts)
        start = first;

    for (uint32_t pass = 0; pass < 2u; pass++) {
        uint32_t lo = (pass == 0u) ? start : first;
        uint32_t hi = (pass == 0u) ? anox_ge.max_edicts : start;
        for (uint32_t i = lo; i < hi; i++) {
            if (!anox_edicts[i].base.inuse) {
                anox_edict_t *ent = &anox_edicts[i];
                memset(ent, 0, sizeof(*ent));
                ent->base.inuse = true;
                ent->base.s.number = (int)i;
                ent->scale = 1.0f;
                ent->patrol_idx = -1;
                if (i + 1u > anox_ge.num_edicts)
                    anox_ge.num_edicts = i + 1u;
                anox_alloc_hint = (i + 1u < anox_ge.max_edicts) ? (i + 1u) : first;
                return ent;
            }
        }
    }
    return NULL;
}

void Anox_FreeEdict(anox_edict_t *ent)
{
    if (!ent)
        return;
    anox_gi.unlinkentity(&ent->base);
    int num = ent->base.s.number;
    memset(ent, 0, sizeof(*ent));
    ent->base.s.number = num;
    if (num > anox_maxclients && (uint32_t)num < anox_alloc_hint)
        anox_alloc_hint = (uint32_t)num;
}

static bool anox_music_track_exists(const char *stem)
{
    if (!stem || !stem[0])
        return false;
    static const char *const exts[] = { ".mp3", ".ogg", ".opus", ".flac", ".wav" };
    char p[MAX_QPATH];
    for (size_t i = 0; i < q_countof(exts); i++) {
        if (Q_snprintf(p, sizeof(p), "music/%s%s", stem, exts[i]) < sizeof(p) && FS_FileExists(p))
            return true;
    }
    return false;
}

static void anox_strip_music_spec(const char *src, char *out, size_t out_size)
{
    if (!out || !out_size)
        return;
    out[0] = '\0';
    if (!src || !src[0])
        return;
    char m[MAX_QPATH];
    Q_strlcpy(m, src, sizeof(m));
    for (char *p = m; *p; p++) {
        if (*p == '\\') *p = '/';
    }
    if (!Q_stricmpn(m, "music/", 6))
        memmove(m, m + 6, strlen(m + 6) + 1);
    COM_StripExtension(out, m, out_size);
}

static void anox_curate_map_metadata(const char *mapname)
{
    Q_strlcpy(anox_level.mapname, mapname ? mapname : "", sizeof(anox_level.mapname));
    anox_level.location_title[0] = '\0';
    anox_level.objective[0] = '\0';
    anox_level.music_track[0] = '\0';
    anox_level.battle_music[0] = '\0';
    anox_level.battle_music_active = false;

    static const struct {
        const char *map;
        const char *title;
        const char *objective;
        const char *music;
        const char *battle;
    } curated_maps[] = {
        { "bricksb",        "Anachronox - The Bricks (Boots' Office)", "Explore the Bricks, talk to locals, and check in with Grumpos", "mp3/bricks/bricks_normal_3_0",     "mp3/bricks/bricks_combat_1_0" },
        { "bricksc",        "Anachronox - The Bricks (Central Plaza)", "Investigate leads across the lower Bricks sector",              "mp3/bricks/bricks_normal_1_0",     "mp3/bricks/bricks_combat_1_0" },
        { "bricksd",        "Anachronox - The Bricks (Lower Docks)",   "Explore the industrial lower Bricks walkways",                  "mp3/bricks/bricks_normal_1_0",     "mp3/bricks/bricks_combat_1_0" },
        { "rowdys",         "Anachronox - Rowdy's Bar",                "Speak with patrons and gather intelligence at Rowdy's",         "mp3/rowdys/rowdys",                "mp3/bricks/bricks_combat_1_0" },
        { "slounge",        "Anachronox - S-Lounge",                   "Investigate the underground club in the Bricks",                "mp3/bricks/bricks_normal_2_0",     "mp3/bricks/bricks_combat_2_0" },
        { "redlight",       "Anachronox - Red Light District",         "Navigate the neon alleyways of the Red Light sector",           "mp3/bricks/bricks_normal_2_0",     "mp3/bricks/bricks_combat_2_0" },
        { "tenements",      "Anachronox - The Tenements",              "Search the residential blocks for clues",                       "mp3/bricks/bricks_normal_1_0",     "mp3/bricks/bricks_combat_1_0" },
        { "tours",          "Anachronox - Mystech Tours",              "Visit Mystech Tours and learn about Sunder",                    "mp3/bricks/bricks_normal_1_0",     "mp3/bricks/bricks_combat_1_0" },
        { "museum",         "Anachronox - Anachronox Museum",          "Explore the museum exhibits with Grumpos",                      "mp3/bricks/bricks_normal_2_0",     "mp3/bricks/bricks_combat_2_0" },
        { "starport",       "Anachronox - Starport",                   "Board a shuttle from the Anachronox Starport",                  "mp3/bricks/bricks_normal_1_0",     "mp3/bricks/bricks_combat_1_0" },
        { "senderss",       "Sender Station - Main Concourse",         "Explore Sender Station and meet the travelers",                 "mp3/sender/sendertheme",           "mp3/sender/routubesbattle" },
        { "whitendon",      "Whitendon Village (Sunder)",              "Explore Whitendon, speak with the villagers, and investigate Sunder", "mp3/whitendon/whitendon",   "mp3/whitendon/whitendonbattle" },
        { "demo_whitendon", "Whitendon Village (Sunder)",              "Explore Whitendon, speak with the villagers, and investigate Sunder", "mp3/whitendon/whitendon",   "mp3/hephaestus/levantbattle" },
        { "scommons",       "Sunder - Commons",                        "Explore the academic halls of Sunder Commons",                  "mp3/sunder/sunderamb",             "mp3/whitendon/whitendonbattle" },
        { "baltown",        "Democratus - Baltown",                    "Navigate the floating city of Democratus",                      "mp3/democratus/anox_democratus",   "mp3/democratus/democbattleloop" },
        { "commiteon",      "Democratus - Commiteon Chambers",         "Attend the council assembly of Democratus",                     "mp3/democratus/democdungeonfinal", "mp3/democratus/democbattleloop" },
        { "hephaestus",     "Hephaestus - Magma Overlook",             "Explore the industrial foundry world of Hephaestus",            "mp3/hephaestus/hephaestus",        "mp3/hephaestus/levantbattle" },
        { "hephfactory",    "Hephaestus - MysTech Factory",            "Traverse the MysTech processing foundry",                       "mp3/hephaestus/hephpoor",          "mp3/hephaestus/levantbattle" },
        { "hephlava",       "Hephaestus - Lava Fields",                "Cross the volcanic caverns of Hephaestus",                      "mp3/bricks/bricks_normalug_1_0",   "mp3/hephaestus/levantbattle" },
        { "levant",         "Levant Caverns (Hephaestus)",             "Navigate the volcanic lava caverns and defeat the Granite Golems", "mp3/hephaestus/levanttheme",    "mp3/hephaestus/levantbattle" },
        { "demo_levant",    "Levant Caverns (Hephaestus)",             "Navigate the volcanic lava caverns and defeat the Granite Golems", "mp3/hephaestus/levanttheme",    "mp3/hephaestus/levantbattle" },
        { "krapton",        "Krapton - Comic Metropolis",              "Join Paco in the streets of Krapton",                           "mp3/krapton/kraptontheme",         "mp3/krapton/kraptonrictustheme" },
        { "hive",           "The Hive",                                "Infiltrate the alien Hive labyrinth",                           "mp3/hive/hive_ambient",            "mp3/hive/hive_battle" },
        { "limbus",         "Limbus - Edge of the Universe",           "Confront the anomaly at Limbus",                                "mp3/limbus/limbusamb",             "mp3/limbus/darkservantbattle" },
        { "warshipbay",     "Warship Docking Bay",                     "Explore the docked orbital warship",                            "mp3/theme/anoxtheme",              "mp3/finalscene/finalbattle" },
        { "greattree",      "The Great Tree",                          "Ascend the canopy of the Great Tree",                           "mp3/democratus/democdungeonfinal", "mp3/bricks/bricks_combat_1_0" },
        { "fortress1",      "Fortress - Outer Approach",               "Breach the outer fortress defenses",                            "mp3/fortress/fortress",            "mp3/finalscene/finalbattle" },
        { "demo_flashback", "Anachronox Flashback",                    "Uncover memories of the Anachronox rooftops",                   "mp3/bricks/bricks_bad_place_1_0",  "mp3/hephaestus/levantbattle" },
        { "black",          "Anachronox Title Showcase",               "Use 'map bricksb', 'map whitendon', or 'map demo_whitendon'",   "mp3/theme/anoxtheme",              "" },
    };

    bool matched = false;
    for (size_t i = 0; i < q_countof(curated_maps); i++) {
        if (!Q_stricmp(mapname, curated_maps[i].map)) {
            Q_strlcpy(anox_level.location_title, curated_maps[i].title, sizeof(anox_level.location_title));
            Q_strlcpy(anox_level.objective, curated_maps[i].objective, sizeof(anox_level.objective));
            Q_strlcpy(anox_level.music_track, curated_maps[i].music, sizeof(anox_level.music_track));
            Q_strlcpy(anox_level.battle_music, curated_maps[i].battle, sizeof(anox_level.battle_music));
            matched = true;
            break;
        }
    }
    if (!matched) {
        Q_snprintf(anox_level.location_title, sizeof(anox_level.location_title), "Anachronox: %s", mapname);
        Q_strlcpy(anox_level.objective, "Explore the sector and interact with characters ([SPACE])", sizeof(anox_level.objective));
    }

    if (anox_level.ape_data.level_music[0]) {
        char stripped[MAX_QPATH];
        anox_strip_music_spec(anox_level.ape_data.level_music, stripped, sizeof(stripped));
        if (stripped[0])
            Q_strlcpy(anox_level.music_track, stripped, sizeof(anox_level.music_track));
    }

    if (anox_level.bed_arena.music[0]) {
        char stripped[MAX_QPATH];
        anox_strip_music_spec(anox_level.bed_arena.music, stripped, sizeof(stripped));
        if (stripped[0])
            Q_strlcpy(anox_level.battle_music, stripped, sizeof(anox_level.battle_music));
    }

    /* Verify selected track exists across both retail and demo asset layouts */
    if (!anox_music_track_exists(anox_level.music_track)) {
        static const char *const fallbacks[] = {
            "mp3/sender/sendertheme2",
            "mp3/bricks/bricks_bad_place_1_0",
            "mp3/theme/anoxtheme"
        };
        for (size_t i = 0; i < q_countof(fallbacks); i++) {
            if (i == 0 && !Q_stristr(mapname, "sender"))
                continue;
            if (i == 1 && !Q_stristr(mapname, "brick") && !Q_stristr(mapname, "flash"))
                continue;
            if (anox_music_track_exists(fallbacks[i])) {
                Q_strlcpy(anox_level.music_track, fallbacks[i], sizeof(anox_level.music_track));
                break;
            }
        }
    }

    if (anox_level.battle_music[0] && !anox_music_track_exists(anox_level.battle_music)) {
        if (anox_music_track_exists("mp3/hephaestus/levantbattle"))
            Q_strlcpy(anox_level.battle_music, "mp3/hephaestus/levantbattle", sizeof(anox_level.battle_music));
        else
            anox_level.battle_music[0] = '\0';
    }
}

typedef struct {
    char key[64];
    char val[256];
} anox_kv_t;

static const char *kv_get(const anox_kv_t *kvs, int count, const char *key)
{
    for (int i = 0; i < count; i++) {
        if (!Q_stricmp(kvs[i].key, key))
            return kvs[i].val;
    }
    return NULL;
}

static void parse_vec3(const char *s, vec3_t out)
{
    VectorClear(out);
    if (s)
        sscanf(s, "%f %f %f", &out[0], &out[1], &out[2]);
}

static void anox_spawn_one_entity(const anox_kv_t *kvs, int kv_count, bool is_world)
{
    const char *classname = kv_get(kvs, kv_count, "classname");
    if (!classname || !*classname)
        return;

    if (is_world || !Q_stricmp(classname, "worldspawn")) {
        anox_edict_t *w = &anox_edicts[0];
        memset(w, 0, sizeof(*w));
        w->base.inuse = true;
        w->base.s.number = 0;
        w->base.s.modelindex = 1;
        w->base.solid = SOLID_BSP;
        w->kind = ANOX_ENT_WORLD;
        Q_strlcpy(w->classname, "worldspawn", sizeof(w->classname));

        const char *msg = kv_get(kvs, kv_count, "message");
        if (msg && *msg)
            Q_strlcpy(anox_level.location_title, msg, sizeof(anox_level.location_title));

        const char *sky = kv_get(kvs, kv_count, "sky");
        if (sky && *sky) {
            Q_strlcpy(anox_level.sky_name, sky, sizeof(anox_level.sky_name));
            anox_gi.configstring(CS_SKY, sky);
        } else {
            anox_gi.configstring(CS_SKY, "");
        }
        anox_gi.configstring(CS_SKYAXIS, "0 0 1");
        anox_gi.configstring(CS_SKYROTATE, "0");

        const char *fog = kv_get(kvs, kv_count, "fog");
        if (fog && *fog) {
            float d = 0.0f, r = 0.3f, g = 0.3f, b = 0.4f;
            if (sscanf(fog, "%f %f %f %f", &d, &r, &g, &b) >= 4 && d > 0.0f) {
                anox_level.has_fog = true;
                anox_level.fog_density = Q_clipf(d * 64.0f, 0.001f, 0.08f);
                anox_level.fog_color[0] = Q_clipf(r, 0.0f, 1.0f);
                anox_level.fog_color[1] = Q_clipf(g, 0.0f, 1.0f);
                anox_level.fog_color[2] = Q_clipf(b, 0.0f, 1.0f);
            }
        }
        return;
    }

    /* Skip compile-time lights and groups cleanly. */
    if (!Q_stricmp(classname, "light") || !Q_stricmp(classname, "func_group") ||
        !Q_stricmp(classname, "info_null") || !Q_stricmp(classname, "info_notnull")) {
        return;
    }

    const char *origin_s = kv_get(kvs, kv_count, "origin");
    const char *angle_s  = kv_get(kvs, kv_count, "angle");
    const char *angles_s = kv_get(kvs, kv_count, "angles");
    const char *model_s  = kv_get(kvs, kv_count, "model");
    const char *tname_s  = kv_get(kvs, kv_count, "targetname");
    const char *target_s = kv_get(kvs, kv_count, "target");
    const char *scale_s  = kv_get(kvs, kv_count, "scale");
    const char *seq_s    = kv_get(kvs, kv_count, "sequence");
    if (!seq_s) seq_s    = kv_get(kvs, kv_count, "wsequence");

    vec3_t origin, angles;
    parse_vec3(origin_s, origin);
    VectorClear(angles);
    if (angles_s) {
        parse_vec3(angles_s, angles);
    } else if (angle_s) {
        angles[YAW] = (float)atof(angle_s);
    }

    /* Area portals: open by default so rooms aren't sealed off in exploration. */
    if (!Q_stricmp(classname, "func_areaportal")) {
        const char *style_s = kv_get(kvs, kv_count, "style");
        if (style_s) {
            int portal = atoi(style_s);
            if (portal > 0)
                anox_gi.SetAreaPortalState(portal, true);
        }
        return;
    }

    /* Spawn points */
    if (!Q_stricmp(classname, "info_player_start") ||
        !Q_stricmp(classname, "info_player_deathmatch") ||
        !Q_stricmp(classname, "info_player_coop")) {
        anox_edict_t *ent = Anox_SpawnEdict();
        if (!ent) return;
        ent->kind = ANOX_ENT_SPAWN;
        Q_strlcpy(ent->classname, classname, sizeof(ent->classname));
        if (tname_s) Q_strlcpy(ent->targetname, tname_s, sizeof(ent->targetname));
        VectorCopy(origin, ent->base.s.origin);
        VectorCopy(angles, ent->base.s.angles);
        ent->base.svflags = SVF_NOCLIENT;
        if (anox_level.num_spawns < (int)q_countof(anox_level.spawn_ents))
            anox_level.spawn_ents[anox_level.num_spawns++] = ent->base.s.number;
        return;
    }

    /* Path corners for NPC patrols */
    if (!Q_stricmp(classname, "path_corner")) {
        anox_edict_t *ent = Anox_SpawnEdict();
        if (!ent) return;
        ent->kind = ANOX_ENT_PATH;
        Q_strlcpy(ent->classname, classname, sizeof(ent->classname));
        if (tname_s) Q_strlcpy(ent->targetname, tname_s, sizeof(ent->targetname));
        if (target_s) Q_strlcpy(ent->target, target_s, sizeof(ent->target));
        VectorCopy(origin, ent->base.s.origin);
        ent->base.svflags = SVF_NOCLIENT;
        return;
    }

    /* Ambient speakers (looping WAVs from SOUND.dat) */
    if (!Q_stricmp(classname, "target_speaker")) {
        const char *noise_s = kv_get(kvs, kv_count, "noise");
        const char *sf_s = kv_get(kvs, kv_count, "spawnflags");
        int sf = sf_s ? atoi(sf_s) : 0;
        if (!noise_s || !(sf & 1)) /* Only spawn active looping ambient speakers */
            return;
        int snd = anox_register_existing_sound(noise_s);
        if (snd <= 0)
            return;
        anox_edict_t *ent = Anox_SpawnEdict();
        if (!ent) return;
        ent->kind = ANOX_ENT_SPEAKER;
        Q_strlcpy(ent->classname, classname, sizeof(ent->classname));
        VectorCopy(origin, ent->base.s.origin);
        ent->base.s.sound = snd;
        anox_gi.linkentity(&ent->base);
        return;
    }

    /* Brush models (func_wall, func_door, func_rotating, func_door_rotating) */
    if (model_s && model_s[0] == '*') {
        if (!Q_stricmp(classname, "trigger_multiple") ||
            !Q_stricmp(classname, "trigger_once") ||
            !Q_stricmp(classname, "trigger_console") ||
            !Q_stricmp(classname, "func_fog")) {
            return;
        }

        anox_edict_t *ent = Anox_SpawnEdict();
        if (!ent) return;
        Q_strlcpy(ent->classname, classname, sizeof(ent->classname));
        if (tname_s) Q_strlcpy(ent->targetname, tname_s, sizeof(ent->targetname));
        if (target_s) Q_strlcpy(ent->target, target_s, sizeof(ent->target));
        VectorCopy(origin, ent->base.s.origin);
        VectorCopy(angles, ent->base.s.angles);
        anox_gi.setmodel(&ent->base, model_s);
        ent->base.solid = SOLID_BSP;

        if (!Q_stricmp(classname, "func_door") || !Q_stricmp(classname, "func_door_rotating")) {
            ent->kind = ANOX_ENT_DOOR;
            Q_strlcpy(ent->display_name, "Door", sizeof(ent->display_name));
            VectorCopy(ent->base.s.origin, ent->pos1);
            float yaw = angles[YAW];
            if (yaw == -1.0f) {
                VectorSet(ent->movedir, 0.0f, 0.0f, 1.0f);
            } else if (yaw == -2.0f) {
                VectorSet(ent->movedir, 0.0f, 0.0f, -1.0f);
            } else {
                float rad = yaw * (M_PIf / 180.0f);
                VectorSet(ent->movedir, cosf(rad), sinf(rad), 0.0f);
            }
            const char *lip_s = kv_get(kvs, kv_count, "lip");
            ent->lip = lip_s ? (float)atof(lip_s) : 8.0f;
            float dist = fabsf(ent->movedir[0] * ent->base.size[0]) +
                         fabsf(ent->movedir[1] * ent->base.size[1]) +
                         fabsf(ent->movedir[2] * ent->base.size[2]) - ent->lip;
            if (dist < 16.0f) dist = 64.0f;
            VectorMA(ent->pos1, dist, ent->movedir, ent->pos2);
            const char *spd_s = kv_get(kvs, kv_count, "speed");
            ent->speed = (spd_s && atof(spd_s) > 0.0) ? (float)atof(spd_s) : 120.0f;
            const char *n1 = kv_get(kvs, kv_count, "noise");
            const char *n2 = kv_get(kvs, kv_count, "noise2");
            if (n1) ent->sound_open = anox_register_existing_sound(n1);
            if (n2) ent->sound_close = anox_register_existing_sound(n2);
            if (!ent->sound_close) ent->sound_close = ent->sound_open;
            VectorClear(ent->base.s.angles);
        } else if (!Q_stricmp(classname, "func_rotating")) {
            ent->kind = ANOX_ENT_ROTATING;
            const char *spd_s = kv_get(kvs, kv_count, "speed");
            float spd = (spd_s && atof(spd_s) != 0.0) ? (float)atof(spd_s) : 45.0f;
            VectorSet(ent->avelocity, 0.0f, spd, 0.0f);
        } else {
            ent->kind = ANOX_ENT_PROP;
        }
        anox_gi.linkentity(&ent->base);
        return;
    }

    /* Model-backed entities resolved via MODELS.dat/entity.dat! */
    const anox_entity_def_t *edef = Anox_FindEntityDef(&anox_level.entity_table, classname);
    char mpath[MAX_QPATH] = { 0 };
    if (model_s && *model_s && model_s[0] != '*') {
        Q_strlcpy(mpath, model_s, sizeof(mpath));
    } else if (edef && edef->model_path[0]) {
        Q_strlcpy(mpath, edef->model_path, sizeof(mpath));
    }

    if (!mpath[0])
        return;

    /* Normalize slashes and ensure models/ prefix if needed. */
    for (char *p = mpath; *p; p++) {
        if (*p == '\\') *p = '/';
    }
    if (!FS_FileExists(mpath) && Q_stricmpn(mpath, "models/", 7) != 0) {
        char pref[MAX_QPATH];
        if (Q_snprintf(pref, sizeof(pref), "models/%s", mpath) < sizeof(pref) &&
            FS_FileExists(pref)) {
            Q_strlcpy(mpath, pref, sizeof(mpath));
        }
    }
    if (!FS_FileExists(mpath))
        return;

    int midx = anox_gi.modelindex(mpath);
    if (midx <= 0)
        return;

    anox_edict_t *ent = Anox_SpawnEdict();
    if (!ent)
        return;

    Q_strlcpy(ent->classname, classname, sizeof(ent->classname));
    Q_strlcpy(ent->model_path, mpath, sizeof(ent->model_path));
    if (tname_s) Q_strlcpy(ent->targetname, tname_s, sizeof(ent->targetname));
    if (target_s) Q_strlcpy(ent->target, target_s, sizeof(ent->target));
    Anox_FormatDisplayName(classname, edef ? edef->description : NULL,
                           ent->display_name, sizeof(ent->display_name));

    VectorCopy(origin, ent->base.s.origin);
    VectorCopy(origin, ent->home_origin);
    VectorCopy(angles, ent->base.s.angles);
    ent->base.s.modelindex = midx;

    /* Determine uniform entity scale from map key or entity.dat */
    float sc = 1.0f;
    if (scale_s && *scale_s) {
        vec3_t sv;
        int n = sscanf(scale_s, "%f %f %f", &sv[0], &sv[1], &sv[2]);
        if (n == 1 && sv[0] > 0.01f) sc = sv[0];
        else if (n == 3) sc = (sv[0] + sv[1] + sv[2]) / 3.0f;
    } else if (edef) {
        float avg = (edef->scale[0] + edef->scale[1] + edef->scale[2]) / 3.0f;
        if (avg > 0.05f && avg < 20.0f)
            sc = avg;
    }
    ent->scale = Q_clipf(sc, 0.1f, 10.0f);
    ent->base.s.scale = (ent->scale != 1.0f) ? ent->scale : 0.0f;

    /* Bounding box */
    if (edef && (edef->maxs[2] > edef->mins[2])) {
        VectorScale(edef->mins, ent->scale, ent->base.mins);
        VectorScale(edef->maxs, ent->scale, ent->base.maxs);
    } else {
        VectorSet(ent->base.mins, -16.0f, -16.0f, 0.0f);
        VectorSet(ent->base.maxs, 16.0f, 16.0f, 64.0f);
    }

    /* APE sequence key */
    if (seq_s && *seq_s) {
        ent->has_seq_id = Anox_ParseApeSequenceKey(seq_s, &ent->seq_id);
    } else if (edef && edef->target_seq[0]) {
        ent->has_seq_id = Anox_ParseApeSequenceKey(edef->target_seq, &ent->seq_id);
    } else if (edef && edef->spawn_seq[0]) {
        ent->has_seq_id = Anox_ParseApeSequenceKey(edef->spawn_seq, &ent->seq_id);
    }

    /* Scan MD2 v15 animation frame ranges */
    anox_scan_model_anim(mpath, &ent->anim);
    ent->base.s.frame = ent->anim.idle_first;

    /* Classify entity role */
    if (!Q_stricmpn(classname, "monster_", 8)) {
        ent->kind = ANOX_ENT_MONSTER;
        ent->base.solid = SOLID_BBOX;
        ent->base.svflags |= SVF_MONSTER;
        const anox_gdb_object_t *rec = Anox_FindGdbByClass(&anox_level.gdb_table, classname);
        if (!rec)
            rec = Anox_FindGdbByName(&anox_level.gdb_table, ent->display_name);
        ent->max_hp = (rec && rec->maxhp > 0) ? rec->maxhp : 140;
        if (ent->max_hp > 800) ent->max_hp = 800; /* Keep demo battles snappy */
        ent->hp = ent->max_hp;
        int parsed_dmg = (rec && rec->damage[0]) ? atoi(rec->damage) : 0;
        ent->atk = (parsed_dmg > 0) ? max(10, parsed_dmg / 2) : 16;
        ent->xp_reward = (rec && rec->xp_shares > 0.0f) ? max(50, (int)(rec->xp_shares * 25.0f)) : 75;
        ent->money_reward = (rec && rec->buy_value > 0) ? rec->buy_value : 45;
        ent->speed = (edef && edef->speed > 10.0f) ? edef->speed : 95.0f;
        anox_level.num_monsters++;
    } else if (!Q_stricmpn(classname, "npc_", 4) || !Q_stricmpn(classname, "character_", 10)) {
        ent->kind = ANOX_ENT_NPC;
        ent->base.solid = SOLID_BBOX;
        ent->speed = (edef && edef->speed > 10.0f) ? edef->speed : 75.0f;
        anox_level.num_npcs++;
    } else if (Q_stristr(classname, "chest") || Q_stristr(classname, "crate") ||
               Q_stristr(classname, "safe") || Q_stristr(classname, "locker")) {
        ent->kind = ANOX_ENT_CHEST;
        ent->base.solid = SOLID_BBOX;
        ent->money_reward = 50;
        anox_level.num_props++;
    } else if (!Q_stricmpn(classname, "get_", 4) || Q_stristr(classname, "mystech") ||
               Q_stristr(classname, "healer")) {
        ent->kind = ANOX_ENT_PICKUP;
        ent->base.solid = SOLID_NOT;
        ent->base.s.effects |= EF_ROTATE;
        ent->money_reward = 25;
        anox_level.num_props++;
    } else {
        ent->kind = ANOX_ENT_PROP;
        /* Decorative glowindows, squibs, foliage, and small objects remain non-solid
         * so players never snag while exploring narrow streets. */
        bool make_solid = edef && edef->solidflag > 0 &&
                          !Q_stristr(classname, "glowindow") &&
                          !Q_stristr(classname, "squib") &&
                          !Q_stristr(classname, "wtree");
        ent->base.solid = make_solid ? SOLID_BBOX : SOLID_NOT;
        if (!Q_stricmp(classname, "intro_anoxlogo")) {
            /* Present the iconic Anachronox planetoid logo clearly in front of the camera on black.bsp */
            VectorSet(ent->avelocity, 0.0f, 18.0f, 0.0f);
            ent->base.solid = SOLID_NOT;
        }
        anox_level.num_props++;
    }

    anox_gi.linkentity(&ent->base);
}

static void anox_resolve_patrol_links(void)
{
    for (uint32_t i = 1; i < anox_ge.num_edicts; i++) {
        anox_edict_t *e = &anox_edicts[i];
        if (!e->base.inuse || !e->target[0])
            continue;
        if (e->kind != ANOX_ENT_NPC && e->kind != ANOX_ENT_PATH)
            continue;
        for (uint32_t j = 1; j < anox_ge.num_edicts; j++) {
            anox_edict_t *t = &anox_edicts[j];
            if (t->base.inuse && t->kind == ANOX_ENT_PATH &&
                t->targetname[0] && !Q_stricmp(t->targetname, e->target)) {
                e->patrol_idx = (int)j;
                break;
            }
        }
    }
}

void Anox_SpawnMapEntities(const char *mapname, const char *entstring, const char *spawnpoint)
{
    (void)spawnpoint;

    Anox_LoadStaticTables();
    Anox_LoadMapTables(mapname);

    /* Clear all non-client edicts */
    for (uint32_t i = 0; i < anox_ge.max_edicts; i++) {
        if (i >= 1u && i <= (uint32_t)anox_maxclients) {
            gclient_t *saved_cl = anox_edicts[i].base.client;
            bool was_inuse = anox_edicts[i].base.inuse;
            if (was_inuse)
                anox_gi.unlinkentity(&anox_edicts[i].base);
            memset(&anox_edicts[i], 0, sizeof(anox_edicts[i]));
            anox_edicts[i].base.s.number = (int)i;
            anox_edicts[i].base.client = saved_cl;
            anox_edicts[i].base.inuse = was_inuse;
            if (saved_cl) {
                anox_client_t *acl = (anox_client_t *)saved_cl;
                acl->companion_ents[0] = 0;
                acl->companion_ents[1] = 0;
                acl->companion_model_missing[0] = false;
                acl->companion_model_missing[1] = false;
            }
        } else {
            if (anox_edicts[i].base.inuse)
                anox_gi.unlinkentity(&anox_edicts[i].base);
            memset(&anox_edicts[i], 0, sizeof(anox_edicts[i]));
            anox_edicts[i].base.s.number = (int)i;
        }
    }
    anox_ge.num_edicts = (uint32_t)anox_maxclients + 1u;
    anox_alloc_hint = anox_ge.num_edicts;

    anox_level.framenum = 0;
    anox_level.time = 0.0f;
    anox_level.has_fog = false;
    anox_level.num_spawns = 0;
    anox_level.num_npcs = 0;
    anox_level.num_monsters = 0;
    anox_level.num_props = 0;
    anox_level.sky_name[0] = '\0';

    anox_curate_map_metadata(mapname);

    /* Precache standard Anachronox UI/action WAV effects from SOUND.dat */
    static const char *const interact_snds[] = {
        "interface/ui_click.wav", "interface/ui_select.wav", "interface/beep1.wav",
        "maps/whitendon/whit_switch.wav"
    };
    static const char *const hit_snds[] = {
        "battle/hit_punch1.wav", "battle/hit_generic.wav", "battle/golem_hit.wav",
        "battle/salamander_hit.wav"
    };
    static const char *const mystech_snds[] = {
        "battle/mystech_cast.wav", "battle/heal.wav", "battle/fire.wav"
    };
    static const char *const pickup_snds[] = {
        "interface/item_get.wav", "interface/ui_select.wav"
    };
    anox_level.sound_interact = anox_pick_first_existing_sound(interact_snds, q_countof(interact_snds));
    anox_level.sound_hit      = anox_pick_first_existing_sound(hit_snds, q_countof(hit_snds));
    anox_level.sound_mystech  = anox_pick_first_existing_sound(mystech_snds, q_countof(mystech_snds));
    anox_level.sound_pickup   = anox_pick_first_existing_sound(pickup_snds, q_countof(pickup_snds));

    /* Parse entity lump */
    const char *p = entstring;
    bool first_ent = true;
    while (p && *p) {
        const char *tok = COM_Parse(&p);
        if (!tok[0])
            break;
        if (strcmp(tok, "{") != 0)
            continue;

        anox_kv_t kvs[64];
        int kv_count = 0;
        while (p && *p) {
            char key[64];
            tok = COM_Parse(&p);
            if (!tok[0] || !strcmp(tok, "}"))
                break;
            Q_strlcpy(key, tok, sizeof(key));
            tok = COM_Parse(&p);
            if (!strcmp(tok, "}"))
                break;
            if (kv_count < (int)q_countof(kvs)) {
                Q_strlcpy(kvs[kv_count].key, key, sizeof(kvs[kv_count].key));
                Q_strlcpy(kvs[kv_count].val, tok, sizeof(kvs[kv_count].val));
                kv_count++;
            }
        }
        anox_spawn_one_entity(kvs, kv_count, first_ent);
        first_ent = false;
    }

    anox_resolve_patrol_links();

    /* On black.bsp, position the camera cleanly looking at intro_anoxlogo if both exist */
    if (!Q_stricmp(mapname, "black")) {
        for (uint32_t i = 1; i < anox_ge.num_edicts; i++) {
            if (anox_edicts[i].base.inuse && !Q_stricmp(anox_edicts[i].classname, "intro_anoxlogo")) {
                if (anox_level.num_spawns > 0) {
                    anox_edict_t *sp = &anox_edicts[anox_level.spawn_ents[0]];
                    VectorCopy(anox_edicts[i].base.s.origin, sp->base.s.origin);
                    sp->base.s.origin[1] -= 180.0f;
                    sp->base.s.origin[2] += 16.0f;
                    VectorSet(sp->base.s.angles, 0.0f, 90.0f, 0.0f);
                }
                break;
            }
        }
    }

    /* Publish map configstrings */
    anox_gi.configstring(CS_NAME, anox_level.location_title);
    anox_gi.configstring(CS_CDTRACK, anox_level.music_track);
    anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_LOCATION, anox_level.location_title);
    anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_OBJECTIVE, anox_level.objective);
    anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_PROMPT, "");
    anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_DLG_SPEAKER, "");
    anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_DLG_LINE1, "");
    anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_DLG_LINE2, "");
    anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_ENEMY_NAME, "");

    if (anox_level.has_fog) {
        char fog_cs[96];
        Q_snprintf(fog_cs, sizeof(fog_cs), "%.5f %.3f %.3f %.3f",
                   anox_level.fog_density,
                   anox_level.fog_color[0],
                   anox_level.fog_color[1],
                   anox_level.fog_color[2]);
        anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_FOG, fog_cs);
    } else {
        anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_FOG, "0 0 0 0");
    }

    Com_Printf("Anachronox: spawned '%s' (%s) - %d NPCs, %d monsters, %d props, %d spawns\n",
               anox_level.mapname, anox_level.location_title,
               anox_level.num_npcs, anox_level.num_monsters,
               anox_level.num_props, anox_level.num_spawns);
}

bool Anox_FindSpawnPoint(const char *spawnpoint, vec3_t out_org, vec3_t out_ang)
{
    VectorSet(out_org, 0.0f, 0.0f, 32.0f);
    VectorClear(out_ang);

    if (anox_level.num_spawns <= 0)
        return false;

    int chosen = anox_level.spawn_ents[0];
    if (spawnpoint && *spawnpoint) {
        for (int i = 0; i < anox_level.num_spawns; i++) {
            anox_edict_t *sp = &anox_edicts[anox_level.spawn_ents[i]];
            if (sp->targetname[0] && !Q_stricmp(sp->targetname, spawnpoint)) {
                chosen = anox_level.spawn_ents[i];
                break;
            }
        }
    } else if ((!Q_stricmp(anox_level.mapname, "demo_levant") || !Q_stricmp(anox_level.mapname, "levant")) &&
               anox_level.num_spawns > 1) {
        /* Prefer 'fromscommons' in the main glowing lava cavern of Levant. */
        for (int i = 0; i < anox_level.num_spawns; i++) {
            anox_edict_t *sp = &anox_edicts[anox_level.spawn_ents[i]];
            if (sp->targetname[0] && !Q_stricmp(sp->targetname, "fromscommons")) {
                chosen = anox_level.spawn_ents[i];
                break;
            }
        }
    }

    VectorCopy(anox_edicts[chosen].base.s.origin, out_org);
    VectorCopy(anox_edicts[chosen].base.s.angles, out_ang);
    out_org[2] += 18.0f;
    return true;
}

static void anox_advance_anim(anox_edict_t *ent, int first, int count, float fps, float dt)
{
    if (count <= 1) {
        ent->base.s.frame = first;
        return;
    }
    ent->anim_accum += dt * fps;
    int offset = ((int)ent->anim_accum) % count;
    if (offset < 0) offset = 0;
    ent->base.s.frame = first + offset;
}

void Anox_RunWorldEntities(float dt)
{
    anox_edict_t *player = (anox_maxclients >= 1 && anox_edicts[1].base.inuse) ? &anox_edicts[1] : NULL;
    anox_client_t *pcl = player ? (anox_client_t *)player->base.client : NULL;

    for (uint32_t i = (uint32_t)anox_maxclients + 1u; i < anox_ge.num_edicts; i++) {
        anox_edict_t *ent = &anox_edicts[i];
        if (!ent->base.inuse)
            continue;

        if (ent->hurt_flash > 0.0f) {
            ent->hurt_flash -= dt;
            if (ent->hurt_flash <= 0.0f) {
                ent->base.s.effects &= ~EF_COLOR_SHELL;
                ent->base.s.renderfx &= ~(RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE);
            }
        }

        if (ent->kind == ANOX_ENT_ROTATING || (ent->kind == ANOX_ENT_PROP && !VectorEmpty(ent->avelocity))) {
            VectorMA(ent->base.s.angles, dt, ent->avelocity, ent->base.s.angles);
            for (int k = 0; k < 3; k++) {
                if (ent->base.s.angles[k] >= 360.0f) ent->base.s.angles[k] -= 360.0f;
                if (ent->base.s.angles[k] < 0.0f)    ent->base.s.angles[k] += 360.0f;
            }
            anox_gi.linkentity(&ent->base);
        } else if (ent->kind == ANOX_ENT_DOOR) {
            float target_frac = ent->door_open ? 1.0f : 0.0f;
            if (fabsf(ent->door_frac - target_frac) > 0.001f) {
                float step = (ent->speed / 96.0f) * dt;
                if (ent->door_frac < target_frac) {
                    ent->door_frac = min(target_frac, ent->door_frac + step);
                } else {
                    ent->door_frac = max(target_frac, ent->door_frac - step);
                }
                for (int k = 0; k < 3; k++) {
                    ent->base.s.origin[k] = ent->pos1[k] + (ent->pos2[k] - ent->pos1[k]) * ent->door_frac;
                }
                anox_gi.linkentity(&ent->base);
            }
        } else if (ent->kind == ANOX_ENT_NPC) {
            bool moving = false;
            if (ent->patrol_idx > 0 && ent->patrol_idx < (int)anox_ge.num_edicts &&
                anox_edicts[ent->patrol_idx].base.inuse) {
                vec3_t delta;
                VectorSubtract(anox_edicts[ent->patrol_idx].base.s.origin, ent->base.s.origin, delta);
                delta[2] = 0.0f;
                float dist = VectorLength(delta);
                /* Pause walking when player is right beside them to talk */
                bool talking_near = player && Distance(player->base.s.origin, ent->base.s.origin) < 110.0f;
                if (!talking_near) {
                    if (dist < 18.0f) {
                        int next = anox_edicts[ent->patrol_idx].patrol_idx;
                        if (next > 0)
                            ent->patrol_idx = next;
                    } else if (dist < 1024.0f) {
                        VectorScale(delta, 1.0f / dist, delta);
                        float step = min(dist, ent->speed * dt);
                        ent->base.s.origin[0] += delta[0] * step;
                        ent->base.s.origin[1] += delta[1] * step;
                        ent->base.s.angles[YAW] = atan2f(delta[1], delta[0]) * (180.0f / M_PIf);
                        anox_gi.linkentity(&ent->base);
                        moving = true;
                    }
                } else {
                    /* Face the player politely when nearby */
                    vec3_t to_p;
                    VectorSubtract(player->base.s.origin, ent->base.s.origin, to_p);
                    ent->base.s.angles[YAW] = atan2f(to_p[1], to_p[0]) * (180.0f / M_PIf);
                }
            }
            if (moving)
                anox_advance_anim(ent, ent->anim.walk_first, ent->anim.walk_count, 10.0f, dt);
            else
                anox_advance_anim(ent, ent->anim.idle_first, ent->anim.idle_count, 8.0f, dt);
        } else if (ent->kind == ANOX_ENT_MONSTER && ent->hp > 0) {
            bool attacking = false;
            if (ent->attack_cd > 0.0f)
                ent->attack_cd -= dt;
            if (player && pcl && pcl->in_game && !pcl->godmode) {
                vec3_t to_p;
                VectorSubtract(player->base.s.origin, ent->base.s.origin, to_p);
                float dist = VectorLength(to_p);
                if (dist < 380.0f) {
                    ent->base.s.angles[YAW] = atan2f(to_p[1], to_p[0]) * (180.0f / M_PIf);
                    if (pcl->combat_ent == ent->base.s.number) {
                        if (dist > 85.0f) {
                            to_p[2] = 0.0f;
                            float d2 = VectorLength(to_p);
                            if (d2 > 1.0f) {
                                VectorScale(to_p, (ent->speed * dt) / d2, to_p);
                                ent->base.s.origin[0] += to_p[0];
                                ent->base.s.origin[1] += to_p[1];
                                anox_gi.linkentity(&ent->base);
                            }
                            anox_advance_anim(ent, ent->anim.run_first, ent->anim.run_count, 12.0f, dt);
                            attacking = true;
                        } else if (ent->attack_cd <= 0.0f) {
                            /* Monster counter-attack during active battle */
                            ent->attack_cd = 2.6f;
                            anox_party_member_t *ldr = &pcl->party[pcl->leader_idx];
                            int dmg = max(4, ent->atk - ldr->def / 3);
                            if (pcl->shield_ticks > 0)
                                dmg = max(2, dmg / 2);
                            ldr->hp = max(1, ldr->hp - dmg);
                            anox_gi.Client_Print(&player->base, PRINT_HIGH,
                                                 va("%s strikes %s for %d damage!\n",
                                                    ent->display_name, ldr->short_name, dmg));
                            if (anox_level.sound_hit > 0)
                                anox_gi.sound(&ent->base, CHAN_WEAPON, anox_level.sound_hit, 0.8f, ATTN_NORM, 0.0f);
                            {
                                vec3_t hitp, hitd = { 0.0f, 0.0f, 1.0f };
                                VectorCopy(player->base.s.origin, hitp);
                                hitp[2] += 24.0f;
                                anox_gi.WriteByte(svc_temp_entity);
                                anox_gi.WriteByte(pcl->shield_ticks > 0 ? TE_SHIELD_SPARKS : TE_SPARKS);
                                anox_gi.WritePosition(hitp);
                                anox_gi.WriteDir(hitd);
                                anox_gi.multicast(hitp, MULTICAST_PVS, false);
                            }
                            anox_advance_anim(ent, ent->anim.attack_first, ent->anim.attack_count, 12.0f, dt);
                            attacking = true;
                        }
                    }
                }
            }
            if (!attacking)
                anox_advance_anim(ent, ent->anim.idle_first, ent->anim.idle_count, 8.0f, dt);
        }
    }
}
