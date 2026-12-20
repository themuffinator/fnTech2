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

#include "common/arena.h"
#ifndef ARENA_NO_FS
#include "common/files.h"
#include "common/zone.h"
#endif

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static void arena_skip_ws_and_comments(const char **pp)
{
    const char *p = *pp;
    while (*p) {
        while (*p && (unsigned char)*p <= ' ')
            p++;
        if (p[0] == '/' && p[1] == '/') {
            p += 2;
            while (*p && *p != '\n')
                p++;
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/'))
                p++;
            if (p[0] == '*' && p[1] == '/')
                p += 2;
            continue;
        }
        break;
    }
    *pp = p;
}

static bool arena_next_token(const char **pp, char *out, size_t out_size)
{
    arena_skip_ws_and_comments(pp);
    const char *p = *pp;
    if (!*p) {
        if (out_size)
            out[0] = '\0';
        return false;
    }

    size_t len = 0;
    bool quoted = false;
    if (*p == '"') {
        quoted = true;
        p++;
        while (*p && *p != '"') {
            if (*p == '\r' || *p == '\n')
                break;
            if (len + 1 < out_size)
                out[len++] = *p;
            p++;
        }
        if (*p == '"')
            p++;
    } else if (*p == '{' || *p == '}') {
        if (len + 1 < out_size)
            out[len++] = *p;
        p++;
    } else {
        while (*p && (unsigned char)*p > ' ' && *p != '{' && *p != '}') {
            if (p[0] == '/' && (p[1] == '/' || p[1] == '*'))
                break;
            if (len + 1 < out_size)
                out[len++] = *p;
            p++;
        }
    }

    if (out_size)
        out[len] = '\0';
    *pp = p;
    return quoted || len > 0;
}

static void arena_sanitize_text(char *dst, size_t dst_size, const char *src)
{
    if (!dst || !dst_size)
        return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t out = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && out + 1 < dst_size; p++) {
        if (*p == '^' && p[1] && (isalnum((unsigned char)p[1]) || p[1] == '^')) {
            if (p[1] == '^') {
                dst[out++] = '^';
            }
            p++;
            continue;
        }
        if (*p >= 0x20u && *p != 0x7fu)
            dst[out++] = (char)*p;
    }
    dst[out] = '\0';
}

unsigned Arena_ParseTypeFlags(const char *type_str)
{
    if (!type_str || !type_str[0])
        return 0;

    unsigned flags = 0;
    const char *p = type_str;
    char tok[32];

    while (*p) {
        while (*p && ((unsigned char)*p <= ' ' || *p == ',' || *p == ';' || *p == '/'))
            p++;
        if (!*p)
            break;
        size_t len = 0;
        while (*p && (unsigned char)*p > ' ' && *p != ',' && *p != ';' && *p != '/') {
            if (len + 1 < sizeof(tok))
                tok[len++] = *p;
            p++;
        }
        tok[len] = '\0';

        if (!Q_stricmp(tok, "sp") || !Q_stricmp(tok, "single") || !Q_stricmp(tok, "singleplayer"))
            flags |= ARENA_TYPE_SP;
        else if (!Q_stricmp(tok, "dm") || !Q_stricmp(tok, "ffa") || !Q_stricmp(tok, "deathmatch") || !Q_stricmp(tok, "ra2"))
            flags |= ARENA_TYPE_DM;
        else if (!Q_stricmp(tok, "team") || !Q_stricmp(tok, "teamdm") || !Q_stricmp(tok, "tdm"))
            flags |= ARENA_TYPE_TEAM;
        else if (!Q_stricmp(tok, "coop") || !Q_stricmp(tok, "cooperative"))
            flags |= ARENA_TYPE_COOP;
        else if (!Q_stricmp(tok, "ctf"))
            flags |= ARENA_TYPE_CTF;
        else if (!Q_stricmp(tok, "3tctf") || !Q_stricmp(tok, "3teamctf"))
            flags |= ARENA_TYPE_3TCTF;
        else if (!Q_stricmp(tok, "tourney") || !Q_stricmp(tok, "duel") || !Q_stricmp(tok, "1v1"))
            flags |= ARENA_TYPE_DUEL;
    }

    return flags;
}

size_t Arena_FormatTypes(unsigned types, char *out, size_t out_size)
{
    if (!out || !out_size)
        return 0;
    out[0] = '\0';

    static const struct {
        unsigned    bit;
        const char  *label;
    } tags[] = {
        { ARENA_TYPE_SP,    "SP" },
        { ARENA_TYPE_COOP,  "COOP" },
        { ARENA_TYPE_DM,    "DM" },
        { ARENA_TYPE_DUEL,  "DUEL" },
        { ARENA_TYPE_TEAM,  "TDM" },
        { ARENA_TYPE_CTF,   "CTF" },
        { ARENA_TYPE_3TCTF, "3TCTF" },
    };

    for (size_t i = 0; i < q_countof(tags); i++) {
        if (!(types & tags[i].bit))
            continue;
        if (out[0])
            Q_strlcat(out, " ", out_size);
        Q_strlcat(out, tags[i].label, out_size);
    }

    return strlen(out);
}

size_t Arena_ParseBuffer(const char *text, arena_info_t *entries, size_t max_entries, size_t *io_count)
{
    if (!text || !text[0] || !entries || !max_entries || !io_count)
        return 0;

    const char *p = text;
    char tok[256];
    size_t parsed = 0;

    while (arena_next_token(&p, tok, sizeof(tok))) {
        if (strcmp(tok, "{") != 0)
            continue;

        arena_info_t cur;
        memset(&cur, 0, sizeof(cur));

        while (arena_next_token(&p, tok, sizeof(tok))) {
            if (!strcmp(tok, "}"))
                break;
            if (!strcmp(tok, "{")) {
                /* Skip unexpected nested block safely */
                int depth = 1;
                while (depth > 0 && arena_next_token(&p, tok, sizeof(tok))) {
                    if (!strcmp(tok, "{")) depth++;
                    else if (!strcmp(tok, "}")) depth--;
                }
                continue;
            }

            char key[64];
            Q_strlcpy(key, tok, sizeof(key));

            char val[256];
            if (!arena_next_token(&p, val, sizeof(val)))
                break;
            if (!strcmp(val, "}"))
                break;

            if (!Q_stricmp(key, "map")) {
                char clean[MAX_QPATH];
                arena_sanitize_text(clean, sizeof(clean), val);
                /* Strip optional .bsp suffix */
                char *ext = COM_FileExtension(clean);
                if (!Q_stricmp(ext, ".bsp"))
                    *ext = '\0';
                Q_strlcpy(cur.map, clean, sizeof(cur.map));
            } else if (!Q_stricmp(key, "longname")) {
                arena_sanitize_text(cur.longname, sizeof(cur.longname), val);
            } else if (!Q_stricmp(key, "type")) {
                arena_sanitize_text(cur.type_str, sizeof(cur.type_str), val);
                cur.types |= Arena_ParseTypeFlags(cur.type_str);
            } else if (!Q_stricmp(key, "bots")) {
                arena_sanitize_text(cur.bots, sizeof(cur.bots), val);
            } else if (!Q_stricmp(key, "fraglimit")) {
                cur.fraglimit = atoi(val);
            }
        }

        if (!cur.map[0])
            continue;

        /* Update existing entry for same map (later override wins), else append */
        bool replaced = false;
        for (size_t i = 0; i < *io_count; i++) {
            if (!Q_stricmp(entries[i].map, cur.map)) {
                entries[i] = cur;
                replaced = true;
                parsed++;
                break;
            }
        }
        if (!replaced && *io_count < max_entries) {
            entries[(*io_count)++] = cur;
            parsed++;
        }
    }

    return parsed;
}

#ifndef ARENA_NO_FS

static uint32_t arena_hash_ci(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (uint32_t)(unsigned char)Q_tolower(*s);
        h *= 16777619u;
    }
    return h ? h : 1u;
}

#define ARENA_HASH_SIZE 1024u

static arena_info_t *g_arenas;
static size_t        g_arena_count;
static bool          g_arena_loaded;
static uint64_t      g_arena_fs_gen;
static uint16_t      g_arena_hash[ARENA_HASH_SIZE];

static char        **g_levelshot_files;
static uint32_t     *g_levelshot_hashes;
static int           g_levelshot_count;
static uint64_t      g_levelshot_fs_gen;
static bool          g_levelshot_scanned;

static void arena_free_levelshots(void)
{
    if (g_levelshot_files) {
        FS_FreeList((void **)g_levelshot_files);
        g_levelshot_files = NULL;
    }
    Z_Free(g_levelshot_hashes);
    g_levelshot_hashes = NULL;
    g_levelshot_count = 0;
    g_levelshot_scanned = false;
    g_levelshot_fs_gen = 0;
}

static void arena_hash_rebuild(void)
{
    memset(g_arena_hash, 0, sizeof(g_arena_hash));
    uint32_t mask = ARENA_HASH_SIZE - 1u;
    for (size_t i = 0; i < g_arena_count; i++) {
        uint32_t pos = arena_hash_ci(g_arenas[i].map) & mask;
        for (uint32_t p = 0; p < ARENA_HASH_SIZE; p++) {
            if (g_arena_hash[pos] == 0) {
                g_arena_hash[pos] = (uint16_t)(i + 1u);
                break;
            }
            pos = (pos + 1u) & mask;
        }
    }
}

static void arena_load_pass(unsigned flags)
{
    int count = 0;
    void **files = FS_ListFiles("scripts", ".arena", flags, &count);
    if (!files || count <= 0) {
        if (files)
            FS_FreeList(files);
        return;
    }

    for (int i = 0; i < count; i++) {
        const char *name = (const char *)files[i];
        if (!name || !name[0])
            continue;

        char path[MAX_QPATH];
        if (Q_snprintf(path, sizeof(path), "scripts/%s", name) >= sizeof(path))
            continue;

        void *raw = NULL;
        int len = FS_LoadFileEx(path, &raw, flags & (FS_TYPE_REAL | FS_TYPE_PAK), TAG_GENERAL);
        if (len > 0 && raw) {
            Arena_ParseBuffer((const char *)raw, g_arenas, ARENA_MAX_ENTRIES, &g_arena_count);
        }
        if (raw)
            FS_FreeFile(raw);
    }

    FS_FreeList(files);
}

void Arena_Shutdown(void)
{
    Z_Free(g_arenas);
    g_arenas = NULL;
    g_arena_count = 0;
    g_arena_loaded = false;
    g_arena_fs_gen = 0;
    memset(g_arena_hash, 0, sizeof(g_arena_hash));
    arena_free_levelshots();
}

void Arena_Reload(void)
{
    uint64_t fs_gen = FS_GetGeneration();
    if (g_arena_loaded && g_arena_fs_gen == fs_gen)
        return;

    if (!g_arenas)
        g_arenas = Z_Mallocz(sizeof(arena_info_t) * ARENA_MAX_ENTRIES);
    g_arena_count = 0;

    /* Load packaged .arena files first, then loose files so loose overrides win */
    arena_load_pass(FS_TYPE_PAK);
    arena_load_pass(FS_TYPE_REAL);
    arena_hash_rebuild();
    g_arena_loaded = true;
    g_arena_fs_gen = fs_gen;
    arena_free_levelshots();
}

size_t Arena_Count(void)
{
    if (!g_arena_loaded || g_arena_fs_gen != FS_GetGeneration())
        Arena_Reload();
    return g_arena_count;
}

const arena_info_t *Arena_FindByMap(const char *mapname)
{
    if (!mapname || !mapname[0])
        return NULL;
    if (!g_arena_loaded || g_arena_fs_gen != FS_GetGeneration())
        Arena_Reload();

    if (g_arena_count == 0)
        return NULL;

    uint32_t mask = ARENA_HASH_SIZE - 1u;
    uint32_t pos = arena_hash_ci(mapname) & mask;
    for (uint32_t p = 0; p < ARENA_HASH_SIZE; p++) {
        uint16_t cur = g_arena_hash[pos];
        if (cur == 0)
            return NULL;
        if (!Q_stricmp(g_arenas[cur - 1u].map, mapname))
            return &g_arenas[cur - 1u];
        pos = (pos + 1u) & mask;
    }
    return NULL;
}

static void arena_ensure_levelshots(void)
{
    uint64_t fs_gen = FS_GetGeneration();
    if (g_levelshot_scanned && g_levelshot_fs_gen == fs_gen)
        return;

    arena_free_levelshots();
    g_levelshot_scanned = true;
    g_levelshot_fs_gen = fs_gen;

    int count = 0;
    void **files = FS_ListFiles("levelshots", ".png;.jpg;.tga;.pcx", 0, &count);
    if (!files || count <= 0) {
        if (files)
            FS_FreeList(files);
        return;
    }

    g_levelshot_files = (char **)files;
    g_levelshot_count = count;
    g_levelshot_hashes = Z_Malloc((size_t)count * sizeof(uint32_t));
    for (int i = 0; i < count; i++) {
        const char *f = g_levelshot_files[i];
        g_levelshot_hashes[i] = f ? arena_hash_ci(f) : 0u;
    }
}

bool Arena_FindLevelshot(const char *mapname, char *out_path, size_t out_size)
{
    if (out_path && out_size)
        out_path[0] = '\0';
    if (!mapname || !mapname[0] || !out_path || !out_size)
        return false;

    arena_ensure_levelshots();
    if (g_levelshot_count <= 0)
        return false;

    static const char *const exts[] = { ".png", ".jpg", ".tga", ".pcx" };
    char fname[MAX_QPATH];

    for (size_t e = 0; e < q_countof(exts); e++) {
        if (Q_snprintf(fname, sizeof(fname), "%s%s", mapname, exts[e]) >= sizeof(fname))
            continue;
        uint32_t h = arena_hash_ci(fname);
        for (int i = 0; i < g_levelshot_count; i++) {
            if (g_levelshot_hashes[i] == h && g_levelshot_files[i] &&
                !Q_stricmp(g_levelshot_files[i], fname)) {
                Q_snprintf(out_path, out_size, "levelshots/%s", g_levelshot_files[i]);
                return true;
            }
        }
    }

    return false;
}

#endif /* !ARENA_NO_FS */
