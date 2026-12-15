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

#include "q1/q1_loc.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/zone.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define Q1_LOC_HASH_SIZE 1024

typedef struct q1_loc_entry_s {
    char                    *key;
    char                    *val;
    struct q1_loc_entry_s   *next;
} q1_loc_entry_t;

static q1_loc_entry_t  *q1_loc_buckets[Q1_LOC_HASH_SIZE];
static int              q1_loc_count;
static cvar_t          *q1_cl_language;
static cvar_t          *q1_language_alias;
static bool             q1_loc_syncing_cvar;

static void Q1_Loc_LanguageChanged(cvar_t *self)
{
    if (q1_loc_syncing_cvar || !self) {
        return;
    }
    q1_loc_syncing_cvar = true;
    const char *val = (self->string && self->string[0]) ? self->string : "english";
    if (self == q1_cl_language && q1_language_alias &&
        Q_stricmp(q1_language_alias->string, val) != 0) {
        Cvar_Set("language", val);
    } else if (self == q1_language_alias && q1_cl_language &&
               Q_stricmp(q1_cl_language->string, val) != 0) {
        Cvar_Set("cl_language", val);
    }
    q1_loc_syncing_cvar = false;
    Q1_Loc_LoadFromVFS();
}

void Q1_Loc_InitCvars(void)
{
    if (!q1_cl_language) {
        q1_cl_language = Cvar_Get("cl_language", "english", CVAR_ARCHIVE);
        if (q1_cl_language) {
            q1_cl_language->changed = Q1_Loc_LanguageChanged;
        }
    }
    if (!q1_language_alias) {
        const char *init_lang = (q1_cl_language && q1_cl_language->string[0])
                                    ? q1_cl_language->string
                                    : "english";
        q1_language_alias = Cvar_Get("language", init_lang, 0);
        if (q1_language_alias) {
            q1_language_alias->changed = Q1_Loc_LanguageChanged;
        }
    }
}

bool Q1_Loc_SanitizeLanguage(const char *lang, char *out, size_t out_sz)
{
    if (!out || !out_sz) {
        return false;
    }
    if (!lang || !lang[0]) {
        Q_strlcpy(out, "english", out_sz);
        return false;
    }

    char clean[32];
    size_t len = 0;
    for (const char *p = lang; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c) || c == '_' || c == '-') {
            if (len + 1 >= sizeof(clean)) {
                Q_strlcpy(out, "english", out_sz);
                return false;
            }
            clean[len++] = (char)tolower(c);
        } else {
            /* Reject path separators, dots, whitespace, or control chars */
            Q_strlcpy(out, "english", out_sz);
            return false;
        }
    }
    clean[len] = '\0';
    if (len == 0) {
        Q_strlcpy(out, "english", out_sz);
        return false;
    }
    Q_strlcpy(out, clean, out_sz);
    return true;
}

int Q1_Loc_BuildFileList(const char *lang, char out_paths[4][64])
{
    if (!out_paths) {
        return 0;
    }
    char clean[32];
    Q1_Loc_SanitizeLanguage(lang, clean, sizeof(clean));

    int count = 0;
    Q_strlcpy(out_paths[count++], "localization/loc_english.txt", 64);
    Q_strlcpy(out_paths[count++], "localization/loc_english_mod.txt", 64);
    if (Q_stricmp(clean, "english") != 0) {
        Q_snprintf(out_paths[count++], 64, "localization/loc_%s.txt", clean);
        Q_snprintf(out_paths[count++], 64, "localization/loc_%s_mod.txt", clean);
    }
    return count;
}

bool Q1_Loc_ParseLayers(const char *const *texts, const size_t *lens, size_t count)
{
    Q1_Loc_Clear();
    if (!texts || !lens || !count) {
        return false;
    }
    bool any = false;
    for (size_t i = 0; i < count; i++) {
        if (texts[i] && lens[i] > 0 && Q1_Loc_ParseMemory(texts[i], lens[i])) {
            any = true;
        }
    }
    return any;
}

static unsigned Q1_Loc_Hash(const char *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++) {
        h ^= (unsigned)(byte)tolower((unsigned char)*s);
        h *= 16777619u;
    }
    return h & (Q1_LOC_HASH_SIZE - 1);
}

static uint64_t q1_loc_loaded_fs_gen = UINT64_MAX;
static char     q1_loc_loaded_lang[64];
static bool     q1_loc_loaded_ok = false;

void Q1_Loc_Clear(void)
{
    for (int i = 0; i < Q1_LOC_HASH_SIZE; i++) {
        q1_loc_entry_t *e = q1_loc_buckets[i];
        while (e) {
            q1_loc_entry_t *next = e->next;
            Z_Free(e->key);
            Z_Free(e->val);
            Z_Free(e);
            e = next;
        }
        q1_loc_buckets[i] = NULL;
    }
    q1_loc_count = 0;
    q1_loc_loaded_fs_gen = UINT64_MAX;
    q1_loc_loaded_lang[0] = '\0';
    q1_loc_loaded_ok = false;
}

static void Q1_Loc_Put(const char *key, const char *val)
{
    if (!key || !key[0] || !val) return;
    unsigned b = Q1_Loc_Hash(key);
    for (q1_loc_entry_t *e = q1_loc_buckets[b]; e; e = e->next) {
        if (!Q_stricmp(e->key, key)) {
            Z_Free(e->val);
            e->val = Z_CopyString(val);
            return;
        }
    }
    q1_loc_entry_t *e = Z_Mallocz(sizeof(*e));
    e->key = Z_CopyString(key);
    e->val = Z_CopyString(val);
    e->next = q1_loc_buckets[b];
    q1_loc_buckets[b] = e;
    q1_loc_count++;
}

const char *Q1_Loc_Lookup(const char *key)
{
    if (!key || !key[0] || !q1_loc_count) return NULL;
    unsigned b = Q1_Loc_Hash(key);
    for (q1_loc_entry_t *e = q1_loc_buckets[b]; e; e = e->next) {
        if (!Q_stricmp(e->key, key)) {
            return e->val;
        }
    }
    return NULL;
}

int Q1_Loc_Count(void)
{
    return q1_loc_count;
}

bool Q1_Loc_ParseMemory(const char *text, size_t len)
{
    if (!text || !len) return false;

    const char *p = text;
    const char *end = text + len;
    /* Skip optional UTF-8 BOM */
    if (len >= 3 && (byte)p[0] == 0xef && (byte)p[1] == 0xbb && (byte)p[2] == 0xbf) {
        p += 3;
    }

    int parsed = 0;
    while (p < end) {
        while (p < end && ((unsigned char)*p <= ' ')) p++;
        if (p >= end) break;

        if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n') p++;
            continue;
        }
        if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) p++;
            if (p + 1 < end) p += 2;
            continue;
        }

        /* Read key up to '=' or whitespace */
        char key[128];
        size_t kl = 0;
        if (*p == '"') {
            p++;
            while (p < end && *p != '"' && *p != '\n') {
                if (kl + 1 < sizeof(key)) key[kl++] = *p;
                p++;
            }
            if (p < end && *p == '"') p++;
        } else {
            while (p < end && *p != '=' && (unsigned char)*p > ' ') {
                if (kl + 1 < sizeof(key)) key[kl++] = *p;
                p++;
            }
        }
        key[kl] = '\0';

        while (p < end && (*p == ' ' || *p == '\t')) p++;
        if (p >= end || *p != '=') {
            while (p < end && *p != '\n') p++;
            continue;
        }
        p++; /* skip '=' */
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        if (p >= end || *p != '"') {
            while (p < end && *p != '\n') p++;
            continue;
        }
        p++; /* skip opening '"' */

        char val[1024];
        size_t vl = 0;
        while (p < end && *p != '"') {
            if (*p == '\\' && p + 1 < end) {
                p++;
                char esc = *p++;
                char ch = esc;
                if (esc == 'n')      ch = '\n';
                else if (esc == 't') ch = '\t';
                else if (esc == 'r') ch = '\r';
                if (vl + 1 < sizeof(val)) val[vl++] = ch;
            } else {
                if (vl + 1 < sizeof(val)) val[vl++] = *p;
                p++;
            }
        }
        if (p < end && *p == '"') p++;
        val[vl] = '\0';

        if (kl > 0) {
            Q1_Loc_Put(key, val);
            parsed++;
        }
    }
    return parsed > 0;
}

static bool Q1_Loc_LoadFileLayered(const char *relpath)
{
    /* Walk VFS layers lowest-to-highest priority so partial mod/addon localization
     * files merge cleanly over base QuakeEX.kpf entries without shadowing keys (#76). */
    static const unsigned layer_flags[] = {
        FS_PATH_BASE | FS_TYPE_PAK  | FS_DIR_BASE,
        FS_PATH_BASE | FS_TYPE_PAK  | FS_DIR_HOME,
        FS_PATH_BASE | FS_TYPE_REAL | FS_DIR_BASE,
        FS_PATH_BASE | FS_TYPE_REAL | FS_DIR_HOME,
        FS_PATH_GAME | FS_TYPE_PAK  | FS_DIR_BASE,
        FS_PATH_GAME | FS_TYPE_PAK  | FS_DIR_HOME,
        FS_PATH_GAME | FS_TYPE_REAL | FS_DIR_BASE,
        FS_PATH_GAME | FS_TYPE_REAL | FS_DIR_HOME
    };

    bool any = false;
    for (size_t i = 0; i < q_countof(layer_flags); i++) {
        char *buf = NULL;
        int len = FS_LoadFileEx(relpath, (void **)&buf, layer_flags[i], TAG_FILESYSTEM);
        if (buf && len > 0) {
            if (Q1_Loc_ParseMemory(buf, (size_t)len)) {
                any = true;
            }
            FS_FreeFile(buf);
        } else if (buf) {
            FS_FreeFile(buf);
        }
    }
    return any;
}

bool Q1_Loc_LoadFromVFS(void)
{
    Q1_Loc_InitCvars();

    const char *raw_lang = "english";
    if (q1_cl_language && q1_cl_language->string[0] &&
        Q_stricmp(q1_cl_language->string, "english") != 0) {
        raw_lang = q1_cl_language->string;
    } else if (q1_language_alias && q1_language_alias->string[0]) {
        raw_lang = q1_language_alias->string;
    } else if (q1_cl_language && q1_cl_language->string[0]) {
        raw_lang = q1_cl_language->string;
    }

    const uint64_t gen = FS_GetGeneration();
    if (q1_loc_loaded_fs_gen == gen && !Q_stricmp(q1_loc_loaded_lang, raw_lang)) {
        return q1_loc_loaded_ok;
    }

    Q1_Loc_Clear();
    q1_loc_loaded_fs_gen = gen;
    Q_strlcpy(q1_loc_loaded_lang, raw_lang, sizeof(q1_loc_loaded_lang));
    q1_loc_loaded_ok = false;

    char files[4][64];
    int file_count = Q1_Loc_BuildFileList(raw_lang, files);

    bool any = false;
    for (int i = 0; i < file_count; i++) {
        if (Q1_Loc_LoadFileLayered(files[i])) {
            any = true;
        }
    }
    q1_loc_loaded_ok = any;
    if (any) {
        Com_DPrintf("Q1_Loc: loaded %d localization entries (lang=%s)\n",
                    q1_loc_count, raw_lang);
    }
    return any;
}

static bool Q1_Loc_IsKeyChar(unsigned char c)
{
    return isalnum(c) || c == '_' || c == '-';
}

size_t Q1_Loc_ExpandArgs(const char *src, const char *const *args, int argc,
                         char *dst, size_t dst_sz)
{
    if (!dst || !dst_sz) return 0;
    if (!src) {
        dst[0] = '\0';
        return 0;
    }
    if (!q1_loc_count && (!args || argc <= 0)) {
        return Q_strlcpy(dst, src, dst_sz);
    }

    /* Pass 1: expand $key tokens into tmp */
    char tmp[2048];
    size_t ti = 0;
    for (const char *p = src; *p && ti + 1 < sizeof(tmp); ) {
        if (*p == '$' && Q1_Loc_IsKeyChar((unsigned char)p[1])) {
            const char *ks = p + 1;
            const char *ke = ks;
            while (*ke && Q1_Loc_IsKeyChar((unsigned char)*ke)) ke++;
            char kbuf[128];
            size_t kl = (size_t)(ke - ks);
            if (kl < sizeof(kbuf)) {
                memcpy(kbuf, ks, kl);
                kbuf[kl] = '\0';
                const char *found = Q1_Loc_Lookup(kbuf);
                if (found) {
                    for (const char *f = found; *f && ti + 1 < sizeof(tmp); f++) {
                        tmp[ti++] = *f;
                    }
                    p = ke;
                    continue;
                }
            }
        }
        tmp[ti++] = *p++;
    }
    tmp[ti] = '\0';

    /* Pass 2: expand positional {0}..{7} and sequential {} placeholders */
    if (!args || argc <= 0) {
        return Q_strlcpy(dst, tmp, dst_sz);
    }
    size_t oi = 0;
    int next_seq = 0;
    for (const char *p = tmp; *p && oi + 1 < dst_sz; ) {
        int idx = -1;
        size_t adv = 0;
        if (p[0] == '{' && p[1] >= '0' && p[1] <= '7' && p[2] == '}') {
            idx = p[1] - '0';
            adv = 3;
        } else if (p[0] == '{' && p[1] == '}') {
            idx = next_seq++;
            adv = 2;
        }
        if (idx >= 0) {
            if (idx < argc && args[idx]) {
                char arg_exp[512];
                Q1_Loc_Expand(args[idx], arg_exp, sizeof(arg_exp));
                for (const char *a = arg_exp; *a && oi + 1 < dst_sz; a++) {
                    dst[oi++] = *a;
                }
            }
            p += adv;
            continue;
        }
        dst[oi++] = *p++;
    }
    dst[oi] = '\0';
    return oi;
}

size_t Q1_Loc_Expand(const char *src, char *dst, size_t dst_sz)
{
    return Q1_Loc_ExpandArgs(src, NULL, 0, dst, dst_sz);
}
