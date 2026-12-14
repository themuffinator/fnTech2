/*
===========================================================================
Copyright (C) 1997-1998 Raven Software Corp.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/h2_defs.h"
#include "q1/q1_wad.h"
#include "common/common.h"
#include "common/files.h"
#include "common/zone.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * strings.txt (newline-delimited localized strings, '^' and '@' -> '\n')
 * ========================================================================= */

static char  *h2_strings_buf;
static char **h2_strings_tab;
static int    h2_strings_count;
static bool   h2_strings_loaded;

/* =========================================================================
 * infolist.txt (newline-delimited mission objectives for +infoplaque)
 * ========================================================================= */

static char  *h2_infolist_buf;
static char **h2_infolist_tab;
static int    h2_infolist_count;
static bool   h2_infolist_loaded;

/* =========================================================================
 * puzzles.txt (key display_name lines)
 * ========================================================================= */

typedef struct {
    char id[32];
    char name[96];
} h2_puzzle_entry_t;

static h2_puzzle_entry_t *h2_puzzles;
static int                h2_puzzles_count;
static bool               h2_puzzles_loaded;

/* =========================================================================
 * maplist.txt (Portal of Praevus alternate progs2.dat map table)
 * Format:
 *   <count>
 *   <mapname> <progs_filename>
 *   (or simple <mapname> lines defaulting to progs2.dat)
 * ========================================================================= */

typedef struct {
    char map[64];
    char progs[64];
} h2_maplist_entry_t;

static h2_maplist_entry_t *h2_maplist;
static int                 h2_maplist_count;
static bool                h2_maplist_loaded;

static bool H2_ParseLineTable(const char *data, size_t len,
                              char **out_buf, char ***out_tab, int *out_count)
{
    Z_Freep(out_buf);
    Z_Freep(out_tab);
    *out_count = 0;

    if (!data || len == 0) {
        return false;
    }

    char *buf = Z_Malloc(len + 1);
    memcpy(buf, data, len);
    buf[len] = '\0';

    int count = 0;
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == '\n') {
            count++;
        }
    }
    if (len > 0 && buf[len - 1] != '\n') {
        count++;
    }
    if (count <= 0) {
        Z_Free(buf);
        return false;
    }

    char **tab = Z_Mallocz(sizeof(char *) * (size_t)count);
    char *s = buf;
    int idx = 0;

    while (*s && idx < count) {
        tab[idx++] = s;
        char *nl = strchr(s, '\n');
        char *end = nl ? nl : (buf + len);
        for (char *p = s; p < end; p++) {
            if (*p == '\r') {
                *p = '\0';
            } else if (*p == '^' || *p == '@') {
                *p = '\n';
            }
        }
        if (!nl) {
            break;
        }
        *nl = '\0';
        s = nl + 1;
    }

    *out_buf = buf;
    *out_tab = tab;
    *out_count = idx;
    return true;
}

bool H2_Strings_LoadFromMemory(const char *data, size_t len)
{
    h2_strings_loaded = true;
    return H2_ParseLineTable(data, len, &h2_strings_buf, &h2_strings_tab, &h2_strings_count);
}

static void H2_Strings_EnsureLoaded(void)
{
    if (h2_strings_loaded) {
        return;
    }
    h2_strings_loaded = true;

    void *raw = NULL;
    int len = FS_LoadFile("strings.txt", &raw);
    if (raw && len > 0) {
        H2_Strings_LoadFromMemory((const char *)raw, (size_t)len);
    }
    if (raw) {
        FS_FreeFile(raw);
    }
}

const char *H2_Strings_Get(int index_0based)
{
    H2_Strings_EnsureLoaded();
    if (index_0based < 0 || index_0based >= h2_strings_count || !h2_strings_tab) {
        return "";
    }
    return h2_strings_tab[index_0based] ? h2_strings_tab[index_0based] : "";
}

int H2_Strings_Count(void)
{
    H2_Strings_EnsureLoaded();
    return h2_strings_count;
}

bool H2_InfoList_LoadFromMemory(const char *data, size_t len)
{
    h2_infolist_loaded = true;
    return H2_ParseLineTable(data, len, &h2_infolist_buf, &h2_infolist_tab, &h2_infolist_count);
}

static void H2_InfoList_EnsureLoaded(void)
{
    if (h2_infolist_loaded) {
        return;
    }
    h2_infolist_loaded = true;

    void *raw = NULL;
    int len = FS_LoadFile("infolist.txt", &raw);
    if (raw && len > 0) {
        H2_InfoList_LoadFromMemory((const char *)raw, (size_t)len);
    }
    if (raw) {
        FS_FreeFile(raw);
    }
}

const char *H2_InfoList_Get(int index_0based)
{
    H2_InfoList_EnsureLoaded();
    if (index_0based < 0 || index_0based >= h2_infolist_count || !h2_infolist_tab) {
        return "";
    }
    return h2_infolist_tab[index_0based] ? h2_infolist_tab[index_0based] : "";
}

int H2_InfoList_Count(void)
{
    H2_InfoList_EnsureLoaded();
    return h2_infolist_count;
}

bool H2_Puzzles_LoadFromMemory(const char *data, size_t len)
{
    Z_Freep(&h2_puzzles);
    h2_puzzles_count = 0;
    h2_puzzles_loaded = true;

    if (!data || len == 0) {
        return false;
    }

    int cap = 32;
    h2_puzzles = Z_Mallocz(sizeof(*h2_puzzles) * (size_t)cap);

    const char *p = data;
    const char *end = data + len;

    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
            p++;
        }
        if (p >= end) {
            break;
        }
        const char *line_end = p;
        while (line_end < end && *line_end != '\n' && *line_end != '\r') {
            line_end++;
        }

        // Skip comment lines
        if (p[0] == '/' && p + 1 < line_end && p[1] == '/') {
            p = line_end;
            continue;
        }

        const char *id_start = p;
        while (p < line_end && *p != ' ' && *p != '\t') {
            p++;
        }
        size_t id_len = (size_t)(p - id_start);

        while (p < line_end && (*p == ' ' || *p == '\t')) {
            p++;
        }
        const char *name_start = p;
        size_t name_len = (size_t)(line_end - name_start);
        while (name_len > 0 && (name_start[name_len - 1] == ' ' || name_start[name_len - 1] == '\t')) {
            name_len--;
        }

        if (id_len > 0 && name_len > 0) {
            if (h2_puzzles_count >= cap) {
                cap *= 2;
                h2_puzzles = Z_Realloc(h2_puzzles, sizeof(*h2_puzzles) * (size_t)cap);
            }
            h2_puzzle_entry_t *e = &h2_puzzles[h2_puzzles_count++];
            if (id_len >= sizeof(e->id)) id_len = sizeof(e->id) - 1;
            if (name_len >= sizeof(e->name)) name_len = sizeof(e->name) - 1;
            memcpy(e->id, id_start, id_len);
            e->id[id_len] = '\0';
            memcpy(e->name, name_start, name_len);
            e->name[name_len] = '\0';
        }
        p = line_end;
    }

    return h2_puzzles_count > 0;
}

static void H2_Puzzles_EnsureLoaded(void)
{
    if (h2_puzzles_loaded) {
        return;
    }
    h2_puzzles_loaded = true;

    void *raw = NULL;
    int len = FS_LoadFile("puzzles.txt", &raw);
    if (raw && len > 0) {
        H2_Puzzles_LoadFromMemory((const char *)raw, (size_t)len);
    }
    if (raw) {
        FS_FreeFile(raw);
    }
}

const char *H2_Puzzles_GetDisplayName(const char *puzzle_id)
{
    if (!puzzle_id || !puzzle_id[0]) {
        return "";
    }
    H2_Puzzles_EnsureLoaded();
    for (int i = 0; i < h2_puzzles_count; i++) {
        if (!Q_stricmp(h2_puzzles[i].id, puzzle_id)) {
            return h2_puzzles[i].name;
        }
    }
    return puzzle_id;
}

bool H2_MapList_LoadFromMemory(const char *data, size_t len)
{
    Z_Freep(&h2_maplist);
    h2_maplist_count = 0;
    h2_maplist_loaded = true;

    if (!data || len == 0) {
        return false;
    }

    int cap = 32;
    h2_maplist = Z_Mallocz(sizeof(*h2_maplist) * (size_t)cap);

    const char *p = data;
    const char *end = data + len;
    bool first_line = true;

    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
            p++;
        }
        if (p >= end) {
            break;
        }
        const char *line_end = p;
        while (line_end < end && *line_end != '\n' && *line_end != '\r') {
            line_end++;
        }
        if (p[0] == '/' && p + 1 < line_end && p[1] == '/') {
            p = line_end;
            continue;
        }

        // First line in Portal of Praevus maplist.txt is an integer count of map names
        if (first_line) {
            first_line = false;
            bool all_digits = true;
            for (const char *q = p; q < line_end; q++) {
                if (!isdigit((unsigned char)*q) && *q != ' ' && *q != '\t') {
                    all_digits = false;
                    break;
                }
            }
            if (all_digits) {
                p = line_end;
                continue;
            }
        }

        const char *m_start = p;
        while (p < line_end && *p != ' ' && *p != '\t') {
            p++;
        }
        size_t m_len = (size_t)(p - m_start);

        while (p < line_end && (*p == ' ' || *p == '\t')) {
            p++;
        }
        const char *pr_start = p;
        while (p < line_end && *p != ' ' && *p != '\t') {
            p++;
        }
        size_t pr_len = (size_t)(p - pr_start);

        if (m_len > 0) {
            if (h2_maplist_count >= cap) {
                cap *= 2;
                h2_maplist = Z_Realloc(h2_maplist, sizeof(*h2_maplist) * (size_t)cap);
            }
            h2_maplist_entry_t *e = &h2_maplist[h2_maplist_count++];
            if (m_len >= sizeof(e->map)) m_len = sizeof(e->map) - 1;
            memcpy(e->map, m_start, m_len);
            e->map[m_len] = '\0';

            if (pr_len > 0) {
                if (pr_len >= sizeof(e->progs)) pr_len = sizeof(e->progs) - 1;
                memcpy(e->progs, pr_start, pr_len);
                e->progs[pr_len] = '\0';
            } else {
                Q_strlcpy(e->progs, "progs2.dat", sizeof(e->progs));
            }
        }
        p = line_end;
    }

    return h2_maplist_count > 0;
}

const char *H2_MapList_ProgsForMap(const char *mapname)
{
    if (!mapname || !mapname[0]) {
        return "progs.dat";
    }
    if (!h2_maplist_loaded) {
        h2_maplist_loaded = true;
        void *raw = NULL;
        int len = FS_LoadFile("maplist.txt", &raw);
        if (raw && len > 0) {
            H2_MapList_LoadFromMemory((const char *)raw, (size_t)len);
        }
        if (raw) {
            FS_FreeFile(raw);
        }
    }

    for (int i = 0; i < h2_maplist_count; i++) {
        if (!Q_stricmp(h2_maplist[i].map, mapname)) {
            if (FS_FileExists(h2_maplist[i].progs)) {
                return h2_maplist[i].progs;
            }
            break;
        }
    }
    return "progs.dat";
}

void H2_Strings_Init(void)
{
    H2_Strings_Shutdown();
}

void H2_Strings_Shutdown(void)
{
    Z_Freep(&h2_strings_buf);
    Z_Freep(&h2_strings_tab);
    h2_strings_count = 0;
    h2_strings_loaded = false;

    Z_Freep(&h2_infolist_buf);
    Z_Freep(&h2_infolist_tab);
    h2_infolist_count = 0;
    h2_infolist_loaded = false;

    Z_Freep(&h2_puzzles);
    h2_puzzles_count = 0;
    h2_puzzles_loaded = false;

    Z_Freep(&h2_maplist);
    h2_maplist_count = 0;
    h2_maplist_loaded = false;
}

const char *H2_ClassName(int class_id)
{
    switch (class_id) {
    case H2_CLASS_PALADIN:      return "Paladin";
    case H2_CLASS_CRUSADER:     return "Crusader";
    case H2_CLASS_NECROMANCER:  return "Necromancer";
    case H2_CLASS_ASSASSIN:     return "Assassin";
    case H2_CLASS_DEMONESS:     return "Demoness";
    case 6:                     return "Dwarf";
    default:                    return "Unknown";
    }
}

const char *H2_DifficultyName(int class_id, int skill)
{
    static const char *const names[5][4] = {
        { "Apprentice", "Squire",    "Adept",       "Lord"         }, /* Paladin */
        { "Gallant",    "Holy Avenger", "Divine Hero", "Legend"    }, /* Crusader */
        { "Sorcerer",   "Dark Servant", "Warlock",  "Lich King"    }, /* Necromancer */
        { "Rogue",      "Cutthroat", "Executioner", "Widow Maker"  }, /* Assassin */
        { "Larva",      "Spawn",     "Fiend",       "She Bitch"    }, /* Demoness */
    };
    int c = Q_clip(class_id - 1, 0, 4);
    int s = Q_clip(skill, 0, 3);
    return names[c][s];
}

/* =========================================================================
 * Hexen II Skin Transparency Decoding (T7G1, T4A4, Holey-0)
 * ========================================================================= */

bool H2_UnpackSkinRGBA(const byte *src, int width, int height,
                       int mdl_flags, byte *dst_rgba, bool *out_has_alpha)
{
    if (!src || !dst_rgba || width <= 0 || height <= 0) {
        return false;
    }

    const uint32_t *pal = Q1_Palette_RGBA_Opaque();
    const size_t pixels = (size_t)width * (size_t)height;
    uint32_t *out = (uint32_t *)dst_rgba;
    bool has_alpha = false;

    if (mdl_flags & H2_MF_TRANSPARENT) {
        /* TF_H2_T7G1: index 0 transparent, odd indices 50% translucent, even opaque */
        for (size_t i = 0; i < pixels; i++) {
            const byte p = src[i];
            if (p == 0) {
                out[i] = COLOR_RGBA(0, 0, 0, 0).u32;
                has_alpha = true;
            } else if (p & 1) {
                out[i] = COLOR_SETA_U8(COLOR_U32(pal[p]), 128).u32;
                has_alpha = true;
            } else {
                out[i] = pal[p];
            }
        }
        if (out_has_alpha) *out_has_alpha = has_alpha;
        return true;
    }

    if (mdl_flags & H2_MF_SPECIAL_TRANS) {
        /* TF_H2_T4A4: hi nibble palette lookup, lo nibble alpha ramp */
        static const byte kColorIndex[16] = {
            0x00, 0x1f, 0x2f, 0x3f, 0x4f, 0x5f, 0x6f, 0x7f,
            0x8f, 0x9f, 0xaf, 0xbf, 0xc7, 0xcf, 0xdf, 0xe7
        };
        static const byte kColorAlpha[16] = {
            25, 51, 76, 102, 114, 127, 140, 153,
            165, 178, 191, 204, 216, 229, 237, 247
        };
        for (size_t i = 0; i < pixels; i++) {
            const byte p = src[i];
            const byte cidx = kColorIndex[p >> 4];
            const byte alpha = kColorAlpha[p & 15];
            out[i] = COLOR_SETA_U8(COLOR_U32(pal[cidx]), alpha).u32;
            has_alpha = true;
        }
        if (out_has_alpha) *out_has_alpha = has_alpha;
        return true;
    }

    if (mdl_flags & H2_MF_HOLEY) {
        /* Solid cutout with palette index 0 transparent */
        return Q1_UnpackIndexedRGBA(src, width, height, false, true, dst_rgba, out_has_alpha);
    }

    return Q1_UnpackIndexedRGBA(src, width, height, false, false, dst_rgba, out_has_alpha);
}

int H2_CalcArmorValue(int class_id, const int armor_pieces[4])
{
    static const int kClassArmorBase[6][4] = {
        { 8,  6,  2,  4 }, /* Paladin */
        { 4,  8,  6,  2 }, /* Crusader */
        { 2,  4,  8,  6 }, /* Necromancer */
        { 6,  2,  4,  8 }, /* Assassin */
        { 6,  2,  4,  8 }, /* Demoness / Succubus */
        { 0, 10, 12, 10 }, /* Dwarf (HexenWorld Siege) */
    };
    if (!armor_pieces || class_id < 1 || class_id > 6) {
        return 0;
    }
    float ac = 0.0f;
    for (int i = 0; i < 4; i++) {
        if (armor_pieces[i] > 0) {
            ac += (float)kClassArmorBase[class_id - 1][i];
            ac += (float)armor_pieces[i] / 5.0f;
        }
    }
    return (int)ac;
}
