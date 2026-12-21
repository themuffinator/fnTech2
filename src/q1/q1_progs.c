/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/q1_progs.h"
#include "q1/h2_defs.h"
#include "q1/qw_defs.h"
#include "q1/hw_defs.h"
#include "q1/q1_server.h"
#include "common/common.h"
#include "common/crc.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/zone.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Q1_PR_RUNAWAY_LIMIT 2000000

q1_pr_state_t q1_pr;

/* =========================================================================
 * 64-bit-safe string handle table
 *   num >= 0 && num < strings_size : offset into progs.dat string lump
 *   -Q1_TEMP_STRINGS <= num <= -1  : rotating temp_strings[-1 - num] (O(1), zero alloc)
 *   num < -Q1_TEMP_STRINGS         : known_strings[(-1 - num) - Q1_TEMP_STRINGS]
 * ========================================================================= */

const char *Q1_PR_GetString(q1_string_t num)
{
    if (num >= 0 && num < q1_pr.strings_size && q1_pr.strings) {
        return q1_pr.strings + num;
    }
    if (num < 0) {
        int slot = -1 - num;
        if (slot < Q1_TEMP_STRINGS) {
            return q1_pr.temp_strings[slot];
        }
        int idx = slot - Q1_TEMP_STRINGS;
        if (idx >= 0 && idx < q1_pr.num_known_strings && q1_pr.known_strings[idx]) {
            return q1_pr.known_strings[idx];
        }
    }
    return "";
}

static uint32_t Q1_PR_HashStr(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (uint32_t)(unsigned char)*s++;
        h *= 16777619u;
    }
    return h;
}

static void Q1_PR_KnownHashInsert(int idx)
{
    if (!q1_pr.known_strings || idx < 0 || !q1_pr.known_strings[idx])
        return;
    if (q1_pr.known_zoned && q1_pr.known_zoned[idx])
        return;

    if (!q1_pr.known_str_hash || (uint32_t)(q1_pr.num_known_strings + 1) * 10u >= q1_pr.known_str_hash_cap * 7u) {
        uint32_t new_cap = q1_pr.known_str_hash_cap ? q1_pr.known_str_hash_cap * 2u : 2048u;
        while (new_cap <= (uint32_t)q1_pr.num_known_strings * 2u) {
            new_cap *= 2u;
        }
        int *ht = Z_Malloc(sizeof(int) * (size_t)new_cap);
        for (uint32_t i = 0; i < new_cap; i++) ht[i] = -1;
        uint32_t mask = new_cap - 1u;
        for (int i = 0; i < q1_pr.num_known_strings; i++) {
            if (q1_pr.known_strings[i] && (!q1_pr.known_zoned || !q1_pr.known_zoned[i])) {
                uint32_t slot = Q1_PR_HashStr(q1_pr.known_strings[i]) & mask;
                while (ht[slot] != -1) {
                    if (!strcmp(q1_pr.known_strings[ht[slot]], q1_pr.known_strings[i]))
                        break;
                    slot = (slot + 1u) & mask;
                }
                if (ht[slot] == -1)
                    ht[slot] = i;
            }
        }
        Z_Freep(&q1_pr.known_str_hash);
        q1_pr.known_str_hash = ht;
        q1_pr.known_str_hash_cap = new_cap;
        return;
    }

    uint32_t mask = q1_pr.known_str_hash_cap - 1u;
    uint32_t slot = Q1_PR_HashStr(q1_pr.known_strings[idx]) & mask;
    while (q1_pr.known_str_hash[slot] != -1) {
        if (!strcmp(q1_pr.known_strings[q1_pr.known_str_hash[slot]], q1_pr.known_strings[idx]))
            return;
        slot = (slot + 1u) & mask;
    }
    q1_pr.known_str_hash[slot] = idx;
}

static q1_string_t Q1_PR_AddKnownString(char *owned, bool zoned)
{
    if (zoned && q1_pr.known_free_top > 0) {
        int idx = q1_pr.known_free_stack[--q1_pr.known_free_top];
        q1_pr.known_strings[idx] = owned;
        q1_pr.known_zoned[idx] = 1;
        return -1 - (Q1_TEMP_STRINGS + idx);
    }
    if (q1_pr.num_known_strings >= q1_pr.max_known_strings) {
        int new_max = q1_pr.max_known_strings ? q1_pr.max_known_strings * 2 : 1024;
        q1_pr.known_strings = Z_Realloc(q1_pr.known_strings, sizeof(char *) * (size_t)new_max);
        q1_pr.known_zoned   = Z_Realloc(q1_pr.known_zoned, sizeof(byte) * (size_t)new_max);
        q1_pr.known_free_stack = Z_Realloc(q1_pr.known_free_stack, sizeof(int) * (size_t)new_max);
        q1_pr.max_known_strings = new_max;
    }
    int idx = q1_pr.num_known_strings++;
    q1_pr.known_strings[idx] = owned;
    q1_pr.known_zoned[idx] = zoned ? 1 : 0;
    if (!zoned) {
        Q1_PR_KnownHashInsert(idx);
    }
    return -1 - (Q1_TEMP_STRINGS + idx);
}

q1_string_t Q1_PR_TempString(const char *s)
{
    if (!s || !s[0]) {
        return 0;
    }
    int slot = q1_pr.temp_string_idx & (Q1_TEMP_STRINGS - 1);
    q1_pr.temp_string_idx++;
    Q_strlcpy(q1_pr.temp_strings[slot], s, Q1_TEMP_STRING_LEN);
    return -1 - slot;
}

q1_string_t Q1_PR_ZoneString(const char *src)
{
    char *copy = Z_CopyString(src ? src : "");
    return Q1_PR_AddKnownString(copy, true);
}

void Q1_PR_UnzoneString(q1_string_t num)
{
    if (num >= -Q1_TEMP_STRINGS) {
        return;
    }
    int idx = (-1 - num) - Q1_TEMP_STRINGS;
    if (idx < 0 || idx >= q1_pr.num_known_strings) {
        return;
    }
    if (q1_pr.known_zoned && q1_pr.known_zoned[idx] && q1_pr.known_strings[idx]) {
        Z_Freep(&q1_pr.known_strings[idx]);
        q1_pr.known_zoned[idx] = 0;
        if (q1_pr.known_free_stack && q1_pr.known_free_top < q1_pr.max_known_strings) {
            q1_pr.known_free_stack[q1_pr.known_free_top++] = idx;
        }
    }
}

q1_string_t Q1_PR_SetEngineString(const char *s)
{
    if (!s || !s[0]) {
        return 0;
    }
    if (q1_pr.strings && s >= q1_pr.strings && s < q1_pr.strings + q1_pr.strings_size) {
        return (q1_string_t)(s - q1_pr.strings);
    }
    if (q1_pr.known_str_hash && q1_pr.known_str_hash_cap > 0) {
        uint32_t mask = q1_pr.known_str_hash_cap - 1u;
        uint32_t slot = Q1_PR_HashStr(s) & mask;
        for (uint32_t p = 0; p < q1_pr.known_str_hash_cap; p++) {
            int idx = q1_pr.known_str_hash[slot];
            if (idx < 0)
                break;
            if (q1_pr.known_strings[idx] && (!q1_pr.known_zoned || !q1_pr.known_zoned[idx]) &&
                !strcmp(q1_pr.known_strings[idx], s)) {
                return -1 - (Q1_TEMP_STRINGS + idx);
            }
            slot = (slot + 1u) & mask;
        }
    } else {
        for (int i = 0; i < q1_pr.num_known_strings; i++) {
            if (q1_pr.known_strings[i] && (!q1_pr.known_zoned || !q1_pr.known_zoned[i]) &&
                !strcmp(q1_pr.known_strings[i], s)) {
                return -1 - (Q1_TEMP_STRINGS + i);
            }
        }
    }
    return Q1_PR_AddKnownString(Z_CopyString(s), false);
}

q1_string_t Q1_PR_AllocString(int buffer_length, char **out_ptr)
{
    if (buffer_length < 1) buffer_length = 1;
    char *mem = Z_Mallocz((size_t)buffer_length);
    if (out_ptr) {
        *out_ptr = mem;
    }
    return Q1_PR_AddKnownString(mem, false);
}

q1_string_t Q1_PR_NewString(const char *src)
{
    if (!src || !src[0]) {
        return 0;
    }
    size_t len = strlen(src);
    char *dst = Z_Malloc(len + 1);
    size_t out = 0;
    for (size_t i = 0; i < len; i++) {
        if (src[i] == '\\' && i + 1 < len) {
            i++;
            if (src[i] == 'n') {
                dst[out++] = '\n';
            } else {
                dst[out++] = '\\';
            }
        } else {
            dst[out++] = src[i];
        }
    }
    dst[out] = '\0';
    return Q1_PR_AddKnownString(dst, false);
}

/* =========================================================================
 * Sandboxed FRIK_FILE path containment & handle lifecycle
 *   All QuakeC file operations are strictly confined to data/<rel> inside
 *   the active homedir/<gamedir> (writes never touch basedir or escape).
 * ========================================================================= */

bool Q1_PR_ValidateFrikPath(const char *rel, char *out_vfs, size_t out_sz)
{
    if (!rel || !rel[0] || !out_vfs || out_sz < 8) {
        return false;
    }
    if (rel[0] == '/' || rel[0] == '\\' || rel[0] == '~') {
        return false;
    }
    char clean[MAX_QPATH];
    size_t oi = 0;
    for (size_t i = 0; rel[i]; i++) {
        unsigned char ch = (unsigned char)rel[i];
        if (ch < 32 || ch == ':' || ch == '*' || ch == '?' ||
            ch == '"' || ch == '<' || ch == '>' || ch == '|') {
            return false;
        }
        if (ch == '\\') {
            ch = '/';
        }
        if (oi + 1 >= sizeof(clean)) {
            return false;
        }
        clean[oi++] = (char)ch;
    }
    clean[oi] = '\0';

    /* Reject any empty, ".", or ".." path component */
    const char *p = clean;
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t clen = slash ? (size_t)(slash - p) : strlen(p);
        if (clen == 0 || (clen == 1 && p[0] == '.') ||
            (clen == 2 && p[0] == '.' && p[1] == '.')) {
            return false;
        }
        if (!slash) break;
        p = slash + 1;
    }

    if (Q_snprintf(out_vfs, out_sz, "data/%s", clean) >= out_sz) {
        return false;
    }
    return true;
}

void Q1_PR_CloseAllFiles(void)
{
    for (int i = 0; i < Q1_MAX_QC_FILES; i++) {
        if (!q1_pr.files[i].used) continue;
        if (q1_pr.files[i].handle) {
            FS_CloseFile(q1_pr.files[i].handle);
            q1_pr.files[i].handle = 0;
        }
        Z_Freep(&q1_pr.files[i].read_buf);
        memset(&q1_pr.files[i], 0, sizeof(q1_pr.files[i]));
    }
}

/* =========================================================================
 * Edict indexing & allocation
 * ========================================================================= */

q1_edict_t *Q1_EDICT_NUM(int n)
{
    if (n < 0 || n >= q1_sv.max_edicts || !q1_sv.edicts || q1_pr.edict_size <= 0) {
        Com_Error(ERR_DROP, "Q1_EDICT_NUM: bad number %d (max %d)", n, q1_sv.max_edicts);
    }
    return (q1_edict_t *)(q1_sv.edicts + (size_t)n * (size_t)q1_pr.edict_size);
}

int Q1_NUM_FOR_EDICT(const q1_edict_t *e)
{
    if (!e || !q1_sv.edicts || q1_pr.edict_size <= 0) {
        return 0;
    }
    ptrdiff_t diff = (const byte *)e - q1_sv.edicts;
    int n = (int)((size_t)diff >> q1_pr.edict_shift);
    if (diff < 0 || n >= q1_sv.max_edicts) {
        Com_Error(ERR_DROP, "Q1_NUM_FOR_EDICT: bad pointer");
    }
    return n;
}

q1_edict_t *Q1_PROG_TO_EDICT(int32_t e)
{
    if (q_unlikely(!q1_sv.edicts || q1_pr.edict_size <= 0)) {
        Com_Error(ERR_DROP, "Q1_PROG_TO_EDICT: no edicts allocated");
    }
    if (q_unlikely((uint32_t)e >= (uint32_t)((size_t)q1_sv.max_edicts << q1_pr.edict_shift) ||
                   ((uint32_t)e & q1_pr.edict_mask) != 0)) {
        Com_Error(ERR_DROP, "Q1_PROG_TO_EDICT: invalid offset %d", e);
    }
    return (q1_edict_t *)(q1_sv.edicts + (size_t)e);
}

int32_t Q1_EDICT_TO_PROG(const q1_edict_t *e)
{
    if (!e || !q1_sv.edicts) {
        return 0;
    }
    return (int32_t)((const byte *)e - q1_sv.edicts);
}

void Q1_ED_ClearEdict(q1_edict_t *e)
{
    memset(&e->v, 0, (size_t)q1_pr.progs->entityfields * 4);
    e->free = false;
    e->alpha = 0;
    e->scale = 0;
    e->sendinterval = false;
}

static int         q1_ed_first_free = INT_MAX;
static int         q1_ed_last_num;
static const void *q1_ed_last_base;

q1_edict_t *Q1_ED_Alloc(void)
{
    int i;
    q1_edict_t *e;

    if (q1_sv.edicts != q1_ed_last_base || q1_sv.num_edicts < q1_ed_last_num) {
        q1_ed_first_free = INT_MAX;
        q1_ed_last_base = q1_sv.edicts;
    }

    int start = q1_svs.maxclients + 1;
    if (q1_ed_first_free > start)
        start = q1_ed_first_free;

    bool saw_delayed_free = false;
    for (i = start; i < q1_sv.num_edicts; i++) {
        e = Q1_EDICT_NUM(i);
        // Retail Q1 rule: wait 2 seconds before reusing a freed edict slot
        if (e->free) {
            if (e->freetime < 2.0f || q1_sv.time - e->freetime > 0.5) {
                if (!saw_delayed_free)
                    q1_ed_first_free = i + 1;
                Q1_ED_ClearEdict(e);
                q1_ed_last_num = q1_sv.num_edicts;
                return e;
            }
            if (!saw_delayed_free) {
                q1_ed_first_free = i;
                saw_delayed_free = true;
            }
        }
    }
    if (!saw_delayed_free)
        q1_ed_first_free = q1_sv.num_edicts;

    i = q1_sv.num_edicts;
    if (i >= q1_sv.max_edicts) {
        // Fallback: reuse any free slot even if recently freed
        for (i = q1_svs.maxclients + 1; i < q1_sv.num_edicts; i++) {
            e = Q1_EDICT_NUM(i);
            if (e->free) {
                Q1_ED_ClearEdict(e);
                q1_ed_last_num = q1_sv.num_edicts;
                return e;
            }
        }
        Com_Error(ERR_DROP, "Q1_ED_Alloc: no free edicts (max %d)", q1_sv.max_edicts);
    }

    q1_sv.num_edicts++;
    q1_ed_last_num = q1_sv.num_edicts;
    e = Q1_EDICT_NUM(i);
    memset(e, 0, (size_t)q1_pr.edict_size);
    Q1_ED_ClearEdict(e);
    return e;
}

void Q1_ED_Free(q1_edict_t *ed)
{
    if (!ed) {
        return;
    }
    int idx = Q1_NUM_FOR_EDICT(ed);
    if (idx > q1_svs.maxclients && idx < q1_ed_first_free)
        q1_ed_first_free = idx;
    Q1_SV_UnlinkEdict(ed);
    ed->free = true;
    ed->v.model = 0;
    ed->v.takedamage = 0;
    ed->v.modelindex = 0;
    ed->v.colormap = 0;
    ed->v.skin = 0;
    ed->v.frame = 0;
    VectorClear(ed->v.origin);
    VectorClear(ed->v.angles);
    ed->v.nextthink = -1.0f;
    ed->v.solid = 0;
    ed->alpha = 0;
    ed->scale = 0;
    ed->freetime = (float)q1_sv.time;
}

/* =========================================================================
 * Symbol lookup
 * ========================================================================= */

static void Q1_PR_BuildSymbolHashes(void)
{
    Z_Freep(&q1_pr.field_hash);
    Z_Freep(&q1_pr.global_hash);
    Z_Freep(&q1_pr.func_hash);
    q1_pr.field_hash_cap = 0;
    q1_pr.global_hash_cap = 0;
    q1_pr.func_hash_cap = 0;

    if (!q1_pr.progs)
        return;

    if (q1_pr.progs->numfielddefs > 0 && q1_pr.fielddefs) {
        uint32_t cap = Q_npot32((uint32_t)q1_pr.progs->numfielddefs * 2u + 8u);
        int *ht = Z_Malloc(sizeof(int) * (size_t)cap);
        for (uint32_t i = 0; i < cap; i++) ht[i] = -1;
        uint32_t mask = cap - 1u;
        for (int i = 0; i < q1_pr.progs->numfielddefs; i++) {
            const char *nm = Q1_PR_GetString(q1_pr.fielddefs[i].s_name);
            if (!nm[0]) continue;
            uint32_t slot = Q1_PR_HashStr(nm) & mask;
            while (ht[slot] != -1) {
                if (!strcmp(Q1_PR_GetString(q1_pr.fielddefs[ht[slot]].s_name), nm))
                    break;
                slot = (slot + 1u) & mask;
            }
            if (ht[slot] == -1) ht[slot] = i;
        }
        q1_pr.field_hash = ht;
        q1_pr.field_hash_cap = cap;
    }

    if (q1_pr.progs->numglobaldefs > 0 && q1_pr.globaldefs) {
        uint32_t cap = Q_npot32((uint32_t)q1_pr.progs->numglobaldefs * 2u + 8u);
        int *ht = Z_Malloc(sizeof(int) * (size_t)cap);
        for (uint32_t i = 0; i < cap; i++) ht[i] = -1;
        uint32_t mask = cap - 1u;
        for (int i = 0; i < q1_pr.progs->numglobaldefs; i++) {
            const char *nm = Q1_PR_GetString(q1_pr.globaldefs[i].s_name);
            if (!nm[0]) continue;
            uint32_t slot = Q1_PR_HashStr(nm) & mask;
            while (ht[slot] != -1) {
                if (!strcmp(Q1_PR_GetString(q1_pr.globaldefs[ht[slot]].s_name), nm))
                    break;
                slot = (slot + 1u) & mask;
            }
            if (ht[slot] == -1) ht[slot] = i;
        }
        q1_pr.global_hash = ht;
        q1_pr.global_hash_cap = cap;
    }

    if (q1_pr.progs->numfunctions > 0 && q1_pr.functions) {
        uint32_t cap = Q_npot32((uint32_t)q1_pr.progs->numfunctions * 2u + 8u);
        int *ht = Z_Malloc(sizeof(int) * (size_t)cap);
        for (uint32_t i = 0; i < cap; i++) ht[i] = -1;
        uint32_t mask = cap - 1u;
        for (int i = 0; i < q1_pr.progs->numfunctions; i++) {
            const char *nm = Q1_PR_GetString(q1_pr.functions[i].s_name);
            if (!nm[0]) continue;
            uint32_t slot = Q1_PR_HashStr(nm) & mask;
            while (ht[slot] != -1) {
                if (!strcmp(Q1_PR_GetString(q1_pr.functions[ht[slot]].s_name), nm))
                    break;
                slot = (slot + 1u) & mask;
            }
            if (ht[slot] == -1) ht[slot] = i;
        }
        q1_pr.func_hash = ht;
        q1_pr.func_hash_cap = cap;
    }
}

q1_ddef32_t *Q1_ED_FindField(const char *name)
{
    if (!q1_pr.progs || !name) return NULL;
    if (name[0] && q1_pr.field_hash && q1_pr.field_hash_cap > 0) {
        uint32_t mask = q1_pr.field_hash_cap - 1u;
        uint32_t slot = Q1_PR_HashStr(name) & mask;
        for (uint32_t p = 0; p < q1_pr.field_hash_cap; p++) {
            int idx = q1_pr.field_hash[slot];
            if (idx < 0) return NULL;
            if (!strcmp(Q1_PR_GetString(q1_pr.fielddefs[idx].s_name), name))
                return &q1_pr.fielddefs[idx];
            slot = (slot + 1u) & mask;
        }
        return NULL;
    }
    for (int i = 0; i < q1_pr.progs->numfielddefs; i++) {
        q1_ddef32_t *d = &q1_pr.fielddefs[i];
        if (!strcmp(Q1_PR_GetString(d->s_name), name)) {
            return d;
        }
    }
    return NULL;
}

q1_ddef32_t *Q1_ED_FindGlobal(const char *name)
{
    if (!q1_pr.progs || !name) return NULL;
    if (name[0] && q1_pr.global_hash && q1_pr.global_hash_cap > 0) {
        uint32_t mask = q1_pr.global_hash_cap - 1u;
        uint32_t slot = Q1_PR_HashStr(name) & mask;
        for (uint32_t p = 0; p < q1_pr.global_hash_cap; p++) {
            int idx = q1_pr.global_hash[slot];
            if (idx < 0) return NULL;
            if (!strcmp(Q1_PR_GetString(q1_pr.globaldefs[idx].s_name), name))
                return &q1_pr.globaldefs[idx];
            slot = (slot + 1u) & mask;
        }
        return NULL;
    }
    for (int i = 0; i < q1_pr.progs->numglobaldefs; i++) {
        q1_ddef32_t *d = &q1_pr.globaldefs[i];
        if (!strcmp(Q1_PR_GetString(d->s_name), name)) {
            return d;
        }
    }
    return NULL;
}

q1_dfunction_t *Q1_ED_FindFunction(const char *name)
{
    if (!q1_pr.progs || !name) return NULL;
    if (name[0] && q1_pr.func_hash && q1_pr.func_hash_cap > 0) {
        uint32_t mask = q1_pr.func_hash_cap - 1u;
        uint32_t slot = Q1_PR_HashStr(name) & mask;
        for (uint32_t p = 0; p < q1_pr.func_hash_cap; p++) {
            int idx = q1_pr.func_hash[slot];
            if (idx < 0) return NULL;
            if (!strcmp(Q1_PR_GetString(q1_pr.functions[idx].s_name), name))
                return &q1_pr.functions[idx];
            slot = (slot + 1u) & mask;
        }
        return NULL;
    }
    for (int i = 0; i < q1_pr.progs->numfunctions; i++) {
        q1_dfunction_t *f = &q1_pr.functions[i];
        if (!strcmp(Q1_PR_GetString(f->s_name), name)) {
            return f;
        }
    }
    return NULL;
}

q1_eval_t *Q1_GetEdictFieldValue(q1_edict_t *ed, int field_ofs)
{
    if (!ed || field_ofs < 0 || !q1_pr.progs || field_ofs >= q1_pr.progs->entityfields) {
        return NULL;
    }
    return (q1_eval_t *)((float *)&ed->v + field_ofs);
}

/* =========================================================================
 * Load progs.dat (PROG_VERSION 6)
 * ========================================================================= */

void Q1_PR_Shutdown(void)
{
    Q1_PR_CloseAllFiles();
    if (q1_pr.known_strings) {
        for (int i = 0; i < q1_pr.num_known_strings; i++) {
            Z_Freep(&q1_pr.known_strings[i]);
        }
        Z_Freep(&q1_pr.known_strings);
    }
    Z_Freep(&q1_pr.known_zoned);
    Z_Freep(&q1_pr.known_free_stack);
    Z_Freep(&q1_pr.known_str_hash);
    Z_Freep(&q1_pr.field_hash);
    Z_Freep(&q1_pr.global_hash);
    Z_Freep(&q1_pr.func_hash);
    Z_Freep(&q1_pr.statements);
    Z_Freep(&q1_pr.globaldefs);
    Z_Freep(&q1_pr.fielddefs);
    Z_Freep(&q1_pr.progs);
    Z_Freep(&q1_pr.active_builtins);
    Z_Freep(&q1_pr.active_builtin_sync);
    memset(&q1_pr, 0, sizeof(q1_pr));
    q1_pr.ofs_alpha      = -1;
    q1_pr.ofs_scale      = -1;
    q1_pr.ofs_items2     = -1;
    q1_pr.ofs_colormod   = -1;
    q1_pr.ofs_glow_size  = -1;
    q1_pr.ofs_glow_color = -1;
    q1_pr.ofs_gravity    = -1;
    q1_pr.ofs_modelflags = -1;
    q1_pr.ofs_pitch_speed = -1;
    q1_pr.ofs_weaponskin = -1;
    q1_pr.ofs_maxspeed = -1;
    q1_pr.ofs_lastruntime = -1;
    memset(&q1_pr.h2_g, -1, sizeof(q1_pr.h2_g));
    q1_pr.h2_g.fn_ClassChangeWeapon = 0;
    q1_pr.h2_g.fn_ClientReEnter = 0;
    q1_pr.h2_g.fn_SmitePlayer = 0;
    memset(&q1_pr.h2_f, -1, sizeof(q1_pr.h2_f));
}

/* =========================================================================
 * Hexen II Field Remapping & Global Shadow Synchronization
 * ========================================================================= */

typedef struct {
    const char *name;
    int         ofs;
    bool        is_vec;
} h2_q1_field_map_t;

static const h2_q1_field_map_t h2_q1_canonical_fields[] = {
#define H2_F_SCALAR(f) { #f, (int)(offsetof(q1_entvars_t, f) / 4), false }
#define H2_F_VEC(f)    { #f, (int)(offsetof(q1_entvars_t, f) / 4), true  }
    H2_F_SCALAR(modelindex),
    H2_F_VEC(absmin),
    H2_F_VEC(absmax),
    H2_F_SCALAR(ltime),
    H2_F_SCALAR(movetype),
    H2_F_SCALAR(solid),
    H2_F_VEC(origin),
    H2_F_VEC(oldorigin),
    H2_F_VEC(velocity),
    H2_F_VEC(angles),
    H2_F_VEC(avelocity),
    H2_F_VEC(punchangle),
    H2_F_SCALAR(classname),
    H2_F_SCALAR(model),
    H2_F_SCALAR(frame),
    H2_F_SCALAR(skin),
    H2_F_SCALAR(effects),
    H2_F_VEC(mins),
    H2_F_VEC(maxs),
    H2_F_VEC(size),
    H2_F_SCALAR(touch),
    H2_F_SCALAR(use),
    H2_F_SCALAR(think),
    H2_F_SCALAR(blocked),
    H2_F_SCALAR(nextthink),
    H2_F_SCALAR(groundentity),
    H2_F_SCALAR(health),
    H2_F_SCALAR(frags),
    H2_F_SCALAR(weapon),
    H2_F_SCALAR(weaponmodel),
    H2_F_SCALAR(weaponframe),
    H2_F_SCALAR(currentammo),
    H2_F_SCALAR(ammo_shells),
    H2_F_SCALAR(ammo_nails),
    H2_F_SCALAR(ammo_rockets),
    H2_F_SCALAR(ammo_cells),
    H2_F_SCALAR(items),
    H2_F_SCALAR(takedamage),
    H2_F_SCALAR(chain),
    H2_F_SCALAR(deadflag),
    H2_F_VEC(view_ofs),
    H2_F_SCALAR(button0),
    H2_F_SCALAR(button1),
    H2_F_SCALAR(button2),
    H2_F_SCALAR(impulse),
    H2_F_SCALAR(fixangle),
    H2_F_VEC(v_angle),
    H2_F_SCALAR(idealpitch),
    H2_F_SCALAR(netname),
    H2_F_SCALAR(enemy),
    H2_F_SCALAR(flags),
    H2_F_SCALAR(colormap),
    H2_F_SCALAR(team),
    H2_F_SCALAR(max_health),
    H2_F_SCALAR(teleport_time),
    H2_F_SCALAR(armortype),
    H2_F_SCALAR(armorvalue),
    H2_F_SCALAR(waterlevel),
    H2_F_SCALAR(watertype),
    H2_F_SCALAR(ideal_yaw),
    H2_F_SCALAR(yaw_speed),
    H2_F_SCALAR(aiment),
    H2_F_SCALAR(goalentity),
    H2_F_SCALAR(spawnflags),
    H2_F_SCALAR(target),
    H2_F_SCALAR(targetname),
    H2_F_SCALAR(dmg_take),
    H2_F_SCALAR(dmg_save),
    H2_F_SCALAR(dmg_inflictor),
    H2_F_SCALAR(owner),
    H2_F_VEC(movedir),
    H2_F_SCALAR(message),
    H2_F_SCALAR(sounds),
    H2_F_SCALAR(noise),
    H2_F_SCALAR(noise1),
    H2_F_SCALAR(noise2),
    H2_F_SCALAR(noise3),
#undef H2_F_SCALAR
#undef H2_F_VEC
};

static int H2_LookupCanonicalField(const char *name, bool *out_is_vec)
{
    if (!name || !name[0]) return -1;
    for (size_t i = 0; i < q_countof(h2_q1_canonical_fields); i++) {
        if (!strcmp(h2_q1_canonical_fields[i].name, name)) {
            if (out_is_vec) *out_is_vec = h2_q1_canonical_fields[i].is_vec;
            return h2_q1_canonical_fields[i].ofs;
        }
    }
    return -1;
}

static void H2_PR_RemapFields(void)
{
    const int old_fields = q1_pr.progs->entityfields;
    if (old_fields <= 0 || old_fields > 16384) {
        return;
    }

    int *old_to_new = Z_Malloc(sizeof(int) * (size_t)old_fields);
    for (int i = 0; i < old_fields; i++) {
        old_to_new[i] = -1;
    }

    int next_free = (int)(sizeof(q1_entvars_t) / 4);

    // Pass 1: map EV_VECTOR fields (keeping _x/_y/_z contiguous)
    for (int i = 0; i < q1_pr.progs->numfielddefs; i++) {
        q1_ddef32_t *d = &q1_pr.fielddefs[i];
        int type = (int)(d->type & ~Q1_DEF_SAVEGLOBAL);
        if (type != Q1_EV_VECTOR) continue;
        int o = (int)d->ofs;
        if (o < 0 || o + 2 >= old_fields) continue;
        if (old_to_new[o] >= 0) continue;

        bool is_vec = false;
        int canon = H2_LookupCanonicalField(Q1_PR_GetString(d->s_name), &is_vec);
        int target = (canon >= 0 && is_vec) ? canon : next_free;
        if (target == next_free) {
            next_free += 3;
        }
        old_to_new[o + 0] = target + 0;
        old_to_new[o + 1] = target + 1;
        old_to_new[o + 2] = target + 2;
    }

    // Pass 2: map remaining scalar fields
    for (int i = 0; i < q1_pr.progs->numfielddefs; i++) {
        q1_ddef32_t *d = &q1_pr.fielddefs[i];
        int o = (int)d->ofs;
        if (o < 0 || o >= old_fields) continue;
        if (old_to_new[o] >= 0) continue;

        bool is_vec = false;
        int canon = H2_LookupCanonicalField(Q1_PR_GetString(d->s_name), &is_vec);
        if (canon >= 0 && !is_vec) {
            old_to_new[o] = canon;
        } else {
            old_to_new[o] = next_free++;
        }
    }

    // Pass 3: ensure any unnamed/unreferenced slots also get valid remaps
    for (int i = 0; i < old_fields; i++) {
        if (old_to_new[i] < 0) {
            old_to_new[i] = next_free++;
        }
    }

    // Rewrite fielddefs
    for (int i = 0; i < q1_pr.progs->numfielddefs; i++) {
        int o = (int)q1_pr.fielddefs[i].ofs;
        if (o >= 0 && o < old_fields) {
            q1_pr.fielddefs[i].ofs = (uint32_t)old_to_new[o];
        }
    }

    // Identify all EV_FIELD global slots (both declared globaldefs & static OP_LOAD/OP_ADDRESS constants)
    const int numglobals = q1_pr.progs->numglobals;
    byte *is_field_global = Z_Mallocz((size_t)numglobals);
    byte *is_local_slot   = Z_Mallocz((size_t)numglobals);

    for (int i = 0; i < q1_pr.progs->numfunctions; i++) {
        const q1_dfunction_t *f = &q1_pr.functions[i];
        if (f->first_statement < 0) continue;
        int start = f->parm_start;
        int end   = start + f->locals;
        if (start < 0) start = 0;
        if (end > numglobals) end = numglobals;
        for (int g = start; g < end; g++) {
            is_local_slot[g] = 1;
        }
    }

    for (int i = 0; i < q1_pr.progs->numglobaldefs; i++) {
        const q1_ddef32_t *gd = &q1_pr.globaldefs[i];
        int type = (int)(gd->type & ~Q1_DEF_SAVEGLOBAL);
        if (type == Q1_EV_FIELD && (int)gd->ofs >= 0 && (int)gd->ofs < numglobals) {
            is_field_global[gd->ofs] = 1;
        }
    }

    for (int i = 0; i < q1_pr.progs->numstatements; i++) {
        const q1_dstatement32_t *st = &q1_pr.statements[i];
        if ((st->op >= Q1_OP_LOAD_F && st->op <= Q1_OP_LOAD_FNC) ||
            st->op == Q1_OP_LOAD_I || st->op == Q1_OP_ADDRESS) {
            int b = st->b;
            if (b >= Q1_RESERVED_OFS && b < numglobals && !is_local_slot[b]) {
                is_field_global[b] = 1;
            }
        }
    }

    int32_t *gints = (int32_t *)q1_pr.globals;
    for (int g = 0; g < numglobals; g++) {
        if (!is_field_global[g]) continue;
        int val = gints[g];
        if (val >= 0 && val < old_fields) {
            gints[g] = old_to_new[val];
        }
    }

    q1_pr.progs->entityfields = next_free;
    size_t raw_ed_sz = offsetof(q1_edict_t, v) + (size_t)q1_pr.progs->entityfields * 4;
    uint32_t pow2_sz = Q_npot32((uint32_t)((raw_ed_sz + 7) & ~((size_t)7)));
    if (pow2_sz < 64u) pow2_sz = 64u;
    q1_pr.edict_size = (int)pow2_sz;
    q1_pr.edict_mask = pow2_sz - 1u;
    uint32_t shift = 0;
    while ((1u << shift) < pow2_sz) shift++;
    q1_pr.edict_shift = shift;

    Z_Free(is_local_slot);
    Z_Free(is_field_global);
    Z_Free(old_to_new);
}

static int32_t H2_FindGlobalOfs(const char *name)
{
    q1_ddef32_t *d = Q1_ED_FindGlobal(name);
    return d ? (int32_t)d->ofs : -1;
}

static int H2_FindFieldOfs(const char *name)
{
    q1_ddef32_t *d = Q1_ED_FindField(name);
    return d ? (int)d->ofs : -1;
}

static q1_func_t H2_FindFuncIdx(const char *name)
{
    q1_dfunction_t *f = Q1_ED_FindFunction(name);
    return f ? (q1_func_t)(f - q1_pr.functions) : 0;
}

static void H2_PR_BindSymbols(void)
{
    memset(&q1_pr.h2_g, -1, sizeof(q1_pr.h2_g));
    q1_pr.h2_g.fn_ClassChangeWeapon = 0;
    q1_pr.h2_g.fn_ClientReEnter = 0;
    q1_pr.h2_g.fn_SmitePlayer = 0;
    memset(&q1_pr.h2_f, -1, sizeof(q1_pr.h2_f));
    memset(&q1_pr.h2_shadow_globals, 0, sizeof(q1_pr.h2_shadow_globals));

    q1_pr.h2_g.self               = H2_FindGlobalOfs("self");
    q1_pr.h2_g.other              = H2_FindGlobalOfs("other");
    q1_pr.h2_g.world              = H2_FindGlobalOfs("world");
    q1_pr.h2_g.time               = H2_FindGlobalOfs("time");
    q1_pr.h2_g.frametime          = H2_FindGlobalOfs("frametime");
    q1_pr.h2_g.newmis             = H2_FindGlobalOfs("newmis");
    q1_pr.h2_g.force_retouch      = H2_FindGlobalOfs("force_retouch");
    q1_pr.h2_g.mapname            = H2_FindGlobalOfs("mapname");
    q1_pr.h2_g.startspot          = H2_FindGlobalOfs("startspot");
    q1_pr.h2_g.deathmatch         = H2_FindGlobalOfs("deathmatch");
    q1_pr.h2_g.randomclass        = H2_FindGlobalOfs("randomclass");
    q1_pr.h2_g.coop               = H2_FindGlobalOfs("coop");
    q1_pr.h2_g.teamplay           = H2_FindGlobalOfs("teamplay");
    q1_pr.h2_g.serverflags        = H2_FindGlobalOfs("serverflags");
    q1_pr.h2_g.total_secrets      = H2_FindGlobalOfs("total_secrets");
    q1_pr.h2_g.total_monsters     = H2_FindGlobalOfs("total_monsters");
    q1_pr.h2_g.found_secrets      = H2_FindGlobalOfs("found_secrets");
    q1_pr.h2_g.killed_monsters    = H2_FindGlobalOfs("killed_monsters");
    for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
        char pname[16];
        Q_snprintf(pname, sizeof(pname), "parm%d", i + 1);
        q1_pr.h2_g.parm[i] = H2_FindGlobalOfs(pname);
    }
    q1_pr.h2_g.v_forward          = H2_FindGlobalOfs("v_forward");
    q1_pr.h2_g.v_up               = H2_FindGlobalOfs("v_up");
    q1_pr.h2_g.v_right            = H2_FindGlobalOfs("v_right");
    q1_pr.h2_g.trace_allsolid     = H2_FindGlobalOfs("trace_allsolid");
    q1_pr.h2_g.trace_startsolid   = H2_FindGlobalOfs("trace_startsolid");
    q1_pr.h2_g.trace_fraction     = H2_FindGlobalOfs("trace_fraction");
    q1_pr.h2_g.trace_endpos       = H2_FindGlobalOfs("trace_endpos");
    q1_pr.h2_g.trace_plane_normal = H2_FindGlobalOfs("trace_plane_normal");
    q1_pr.h2_g.trace_plane_dist   = H2_FindGlobalOfs("trace_plane_dist");
    q1_pr.h2_g.trace_ent          = H2_FindGlobalOfs("trace_ent");
    q1_pr.h2_g.trace_inopen       = H2_FindGlobalOfs("trace_inopen");
    q1_pr.h2_g.trace_inwater      = H2_FindGlobalOfs("trace_inwater");
    q1_pr.h2_g.msg_entity         = H2_FindGlobalOfs("msg_entity");
    q1_pr.h2_g.cycle_wrapped      = H2_FindGlobalOfs("cycle_wrapped");
    q1_pr.h2_g.cl_playerclass     = H2_FindGlobalOfs("cl_playerclass");
    q1_pr.h2_g.dmMode             = H2_FindGlobalOfs("dmMode");
    q1_pr.h2_g.max_players        = H2_FindGlobalOfs("max_players");
    q1_pr.h2_g.defLosses          = H2_FindGlobalOfs("defLosses");
    q1_pr.h2_g.attLosses          = H2_FindGlobalOfs("attLosses");
    q1_pr.h2_g.damageScale        = H2_FindGlobalOfs("damageScale");
    q1_pr.h2_g.meleeDamScale      = H2_FindGlobalOfs("meleeDamScale");
    q1_pr.h2_g.shyRespawn         = H2_FindGlobalOfs("shyRespawn");
    q1_pr.h2_g.spartanPrint       = H2_FindGlobalOfs("spartanPrint");
    q1_pr.h2_g.manaScale          = H2_FindGlobalOfs("manaScale");
    q1_pr.h2_g.tomeMode           = H2_FindGlobalOfs("tomeMode");
    q1_pr.h2_g.tomeRespawn        = H2_FindGlobalOfs("tomeRespawn");
    q1_pr.h2_g.w2Respawn          = H2_FindGlobalOfs("w2Respawn");
    q1_pr.h2_g.altRespawn         = H2_FindGlobalOfs("altRespawn");
    q1_pr.h2_g.fixedLevel         = H2_FindGlobalOfs("fixedLevel");
    q1_pr.h2_g.autoItems          = H2_FindGlobalOfs("autoItems");
    q1_pr.h2_g.easyFourth         = H2_FindGlobalOfs("easyFourth");
    q1_pr.h2_g.patternRunner      = H2_FindGlobalOfs("patternRunner");
    q1_pr.h2_g.exp_mult           = H2_FindGlobalOfs("exp_mult");

    q1_pr.h2_shadow_globals.main              = H2_FindFuncIdx("main");
    q1_pr.h2_shadow_globals.StartFrame        = H2_FindFuncIdx("StartFrame");
    q1_pr.h2_shadow_globals.PlayerPreThink    = H2_FindFuncIdx("PlayerPreThink");
    q1_pr.h2_shadow_globals.PlayerPostThink   = H2_FindFuncIdx("PlayerPostThink");
    q1_pr.h2_shadow_globals.ClientKill        = H2_FindFuncIdx("ClientKill");
    q1_pr.h2_shadow_globals.ClientConnect     = H2_FindFuncIdx("ClientConnect");
    q1_pr.h2_shadow_globals.PutClientInServer = H2_FindFuncIdx("PutClientInServer");
    q1_pr.h2_shadow_globals.ClientDisconnect  = H2_FindFuncIdx("ClientDisconnect");
    q1_pr.h2_shadow_globals.SetNewParms       = H2_FindFuncIdx("SetNewParms");
    q1_pr.h2_shadow_globals.SetChangeParms    = H2_FindFuncIdx("SetChangeParms");
    q1_pr.h2_g.fn_ClassChangeWeapon           = H2_FindFuncIdx("ClassChangeWeapon");
    q1_pr.h2_g.fn_ClientReEnter               = H2_FindFuncIdx("ClientReEnter");
    q1_pr.h2_g.fn_SmitePlayer                 = H2_FindFuncIdx("SmitePlayer");

    /* Bind Hexen II extra entity fields */
    q1_pr.h2_f.drawflags        = H2_FindFieldOfs("drawflags");
    q1_pr.h2_f.abslight         = H2_FindFieldOfs("abslight");
    q1_pr.h2_f.scale            = H2_FindFieldOfs("scale");
    q1_pr.h2_f.hull             = H2_FindFieldOfs("hull");
    q1_pr.h2_f.movechain        = H2_FindFieldOfs("movechain");
    q1_pr.h2_f.chainmoved       = H2_FindFieldOfs("chainmoved");
    q1_pr.h2_f.playerclass      = H2_FindFieldOfs("playerclass");
    q1_pr.h2_f.level            = H2_FindFieldOfs("level");
    q1_pr.h2_f.intelligence     = H2_FindFieldOfs("intelligence");
    q1_pr.h2_f.wisdom           = H2_FindFieldOfs("wisdom");
    q1_pr.h2_f.strength         = H2_FindFieldOfs("strength");
    q1_pr.h2_f.dexterity        = H2_FindFieldOfs("dexterity");
    q1_pr.h2_f.bluemana         = H2_FindFieldOfs("bluemana");
    q1_pr.h2_f.greenmana        = H2_FindFieldOfs("greenmana");
    q1_pr.h2_f.experience       = H2_FindFieldOfs("experience");

    static const char *const kArtiFields[H2_NUM_ARTIFACTS] = {
        "cnt_torch", "cnt_h_boost", "cnt_sh_boost", "cnt_mana_boost", "cnt_teleport",
        "cnt_tome", "cnt_summon", "cnt_invisibility", "cnt_glyph", "cnt_haste",
        "cnt_blast", "cnt_polymorph", "cnt_flight", "cnt_cubeofforce", "cnt_invincibility"
    };
    for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
        q1_pr.h2_f.cnt_artifacts[i] = H2_FindFieldOfs(kArtiFields[i]);
    }
    q1_pr.h2_f.artifact_active  = H2_FindFieldOfs("artifact_active");
    q1_pr.h2_f.artifact_low     = H2_FindFieldOfs("artifact_low");
    q1_pr.h2_f.cameramode       = H2_FindFieldOfs("cameramode");
    q1_pr.h2_f.hasted           = H2_FindFieldOfs("hasted");
    q1_pr.h2_f.inventory        = H2_FindFieldOfs("inventory");
    q1_pr.h2_f.rings_active     = H2_FindFieldOfs("rings_active");
    q1_pr.h2_f.rings_low        = H2_FindFieldOfs("rings_low");
    q1_pr.h2_f.armor[0]         = H2_FindFieldOfs("armor_helmet");
    q1_pr.h2_f.armor[1]         = H2_FindFieldOfs("armor_amulet");
    q1_pr.h2_f.armor[2]         = H2_FindFieldOfs("armor_breastplate");
    q1_pr.h2_f.armor[3]         = H2_FindFieldOfs("armor_bracer");
    q1_pr.h2_f.ring_t[0]        = H2_FindFieldOfs("ring_flight");
    q1_pr.h2_f.ring_t[1]        = H2_FindFieldOfs("ring_water");
    q1_pr.h2_f.ring_t[2]        = H2_FindFieldOfs("ring_turning");
    q1_pr.h2_f.ring_t[3]        = H2_FindFieldOfs("ring_regeneration");
    for (int i = 0; i < 8; i++) {
        char pname[20];
        Q_snprintf(pname, sizeof(pname), "puzzle_inv%d", i + 1);
        q1_pr.h2_f.puzzle_inv[i] = H2_FindFieldOfs(pname);
    }
    q1_pr.h2_f.max_mana         = H2_FindFieldOfs("max_mana");
    q1_pr.h2_f.friction         = H2_FindFieldOfs("friction");
    q1_pr.h2_f.idealroll        = H2_FindFieldOfs("idealroll");
    q1_pr.h2_f.light_level      = H2_FindFieldOfs("light_level");
    q1_pr.h2_f.flags2           = H2_FindFieldOfs("flags2");
    q1_pr.h2_f.rings            = H2_FindFieldOfs("rings");
    q1_pr.h2_f.thingtype        = H2_FindFieldOfs("thingtype");
    q1_pr.h2_f.siege_team       = H2_FindFieldOfs("siege_team");
    q1_pr.h2_f.has_portals      = H2_FindFieldOfs("has_portals");
    q1_pr.h2_f.wpn_sound        = H2_FindFieldOfs("wpn_sound");
    q1_pr.h2_f.next_playerclass = H2_FindFieldOfs("next_playerclass");
    q1_pr.h2_f.targAng          = H2_FindFieldOfs("targAng");
    q1_pr.h2_f.targPitch        = H2_FindFieldOfs("targPitch");
    q1_pr.h2_f.targDist         = H2_FindFieldOfs("targDist");
    q1_pr.h2_f.hoverz           = H2_FindFieldOfs("hoverz");
    q1_pr.h2_f.string_index     = H2_FindFieldOfs("string_index");
    q1_pr.h2_f.artifact_flags   = H2_FindFieldOfs("artifact_flags");

    q1_pr.global_struct = &q1_pr.h2_shadow_globals;
    Q1_PR_SyncH2GlobalsOut();
}

void Q1_PR_SyncH2GlobalsIn(void)
{
    if ((!q1_pr.is_hexen2 && !q1_pr.is_qw) || !q1_pr.globals || !q1_pr.progs) return;
    const int n = q1_pr.progs->numglobals;
    const q1_globalvars_t *s = &q1_pr.h2_shadow_globals;
    const h2_global_ofs_t *g = &q1_pr.h2_g;
    int32_t *gi = (int32_t *)q1_pr.globals;
    float   *gf = q1_pr.globals;

#define H2_IN_I(ofs, val) do { if ((ofs) >= 0 && (ofs) < n) gi[(ofs)] = (val); } while (0)
#define H2_IN_F(ofs, val) do { if ((ofs) >= 0 && (ofs) < n) gf[(ofs)] = (val); } while (0)
#define H2_IN_V(ofs, vec) do { if ((ofs) >= 0 && (ofs) + 2 < n) { gf[(ofs)+0] = (vec)[0]; gf[(ofs)+1] = (vec)[1]; gf[(ofs)+2] = (vec)[2]; } } while (0)

    H2_IN_I(g->self, s->self);
    H2_IN_I(g->other, s->other);
    H2_IN_I(g->world, s->world);
    H2_IN_F(g->time, s->time);
    H2_IN_F(g->frametime, s->frametime);
    H2_IN_I(g->newmis, q1_pr.qw_newmis);
    H2_IN_F(g->force_retouch, s->force_retouch);
    H2_IN_I(g->mapname, s->mapname);
    H2_IN_F(g->deathmatch, s->deathmatch);
    H2_IN_F(g->coop, s->coop);
    H2_IN_F(g->teamplay, s->teamplay);
    H2_IN_F(g->serverflags, s->serverflags);
    H2_IN_F(g->total_secrets, s->total_secrets);
    H2_IN_F(g->total_monsters, s->total_monsters);
    H2_IN_F(g->found_secrets, s->found_secrets);
    H2_IN_F(g->killed_monsters, s->killed_monsters);
    const float *sp = &s->parm1;
    for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
        H2_IN_F(g->parm[i], sp[i]);
    }
    H2_IN_V(g->v_forward, s->v_forward);
    H2_IN_V(g->v_up, s->v_up);
    H2_IN_V(g->v_right, s->v_right);
    H2_IN_F(g->trace_allsolid, s->trace_allsolid);
    H2_IN_F(g->trace_startsolid, s->trace_startsolid);
    H2_IN_F(g->trace_fraction, s->trace_fraction);
    H2_IN_V(g->trace_endpos, s->trace_endpos);
    H2_IN_V(g->trace_plane_normal, s->trace_plane_normal);
    H2_IN_F(g->trace_plane_dist, s->trace_plane_dist);
    H2_IN_I(g->trace_ent, s->trace_ent);
    H2_IN_F(g->trace_inopen, s->trace_inopen);
    H2_IN_F(g->trace_inwater, s->trace_inwater);
    H2_IN_I(g->msg_entity, s->msg_entity);

#undef H2_IN_I
#undef H2_IN_F
#undef H2_IN_V
}

void Q1_PR_SyncH2GlobalsOut(void)
{
    if ((!q1_pr.is_hexen2 && !q1_pr.is_qw) || !q1_pr.globals || !q1_pr.progs) return;
    const int n = q1_pr.progs->numglobals;
    q1_globalvars_t *s = &q1_pr.h2_shadow_globals;
    const h2_global_ofs_t *g = &q1_pr.h2_g;
    const int32_t *gi = (const int32_t *)q1_pr.globals;
    const float   *gf = q1_pr.globals;

#define H2_OUT_I(ofs, dst) do { if ((ofs) >= 0 && (ofs) < n) (dst) = gi[(ofs)]; } while (0)
#define H2_OUT_F(ofs, dst) do { if ((ofs) >= 0 && (ofs) < n) (dst) = gf[(ofs)]; } while (0)
#define H2_OUT_V(ofs, vec) do { if ((ofs) >= 0 && (ofs) + 2 < n) { (vec)[0] = gf[(ofs)+0]; (vec)[1] = gf[(ofs)+1]; (vec)[2] = gf[(ofs)+2]; } } while (0)

    H2_OUT_I(g->self, s->self);
    H2_OUT_I(g->other, s->other);
    H2_OUT_I(g->world, s->world);
    H2_OUT_F(g->time, s->time);
    H2_OUT_F(g->frametime, s->frametime);
    H2_OUT_I(g->newmis, q1_pr.qw_newmis);
    H2_OUT_F(g->force_retouch, s->force_retouch);
    H2_OUT_I(g->mapname, s->mapname);
    H2_OUT_F(g->deathmatch, s->deathmatch);
    H2_OUT_F(g->coop, s->coop);
    H2_OUT_F(g->teamplay, s->teamplay);
    H2_OUT_F(g->serverflags, s->serverflags);
    H2_OUT_F(g->total_secrets, s->total_secrets);
    H2_OUT_F(g->total_monsters, s->total_monsters);
    H2_OUT_F(g->found_secrets, s->found_secrets);
    H2_OUT_F(g->killed_monsters, s->killed_monsters);
    float *sp = &s->parm1;
    for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
        H2_OUT_F(g->parm[i], sp[i]);
    }
    H2_OUT_V(g->v_forward, s->v_forward);
    H2_OUT_V(g->v_up, s->v_up);
    H2_OUT_V(g->v_right, s->v_right);
    H2_OUT_F(g->trace_allsolid, s->trace_allsolid);
    H2_OUT_F(g->trace_startsolid, s->trace_startsolid);
    H2_OUT_F(g->trace_fraction, s->trace_fraction);
    H2_OUT_V(g->trace_endpos, s->trace_endpos);
    H2_OUT_V(g->trace_plane_normal, s->trace_plane_normal);
    H2_OUT_F(g->trace_plane_dist, s->trace_plane_dist);
    H2_OUT_I(g->trace_ent, s->trace_ent);
    H2_OUT_F(g->trace_inopen, s->trace_inopen);
    H2_OUT_F(g->trace_inwater, s->trace_inwater);
    H2_OUT_I(g->msg_entity, s->msg_entity);

#undef H2_OUT_I
#undef H2_OUT_F
#undef H2_OUT_V
}

float H2_E_GetFloat(const q1_edict_t *ed, int field_ofs, float def_val)
{
    if (!ed || field_ofs < 0 || !q1_pr.progs || field_ofs >= q1_pr.progs->entityfields) {
        return def_val;
    }
    return ((const float *)&ed->v)[field_ofs];
}

void H2_E_SetFloat(q1_edict_t *ed, int field_ofs, float val)
{
    if (!ed || field_ofs < 0 || !q1_pr.progs || field_ofs >= q1_pr.progs->entityfields) {
        return;
    }
    ((float *)&ed->v)[field_ofs] = val;
}

int32_t H2_E_GetInt(const q1_edict_t *ed, int field_ofs)
{
    if (!ed || field_ofs < 0 || !q1_pr.progs || field_ofs >= q1_pr.progs->entityfields) {
        return 0;
    }
    return ((const int32_t *)&ed->v)[field_ofs];
}

void H2_E_SetInt(q1_edict_t *ed, int field_ofs, int32_t val)
{
    if (!ed || field_ofs < 0 || !q1_pr.progs || field_ofs >= q1_pr.progs->entityfields) {
        return;
    }
    ((int32_t *)&ed->v)[field_ofs] = val;
}

const char *H2_E_GetString(const q1_edict_t *ed, int field_ofs)
{
    int32_t s = H2_E_GetInt(ed, field_ofs);
    return s ? Q1_PR_GetString(s) : "";
}

static bool Q1_CheckSection(int32_t ofs, int32_t count, size_t elem_size, size_t total_len)
{
    if (ofs < 0 || count < 0) return false;
    uint64_t bytes = (uint64_t)count * (uint64_t)elem_size;
    return (uint64_t)ofs + bytes <= (uint64_t)total_len;
}

static inline bool H2_BuiltinNeedsGlobalSync(int idx, bool is_hw);

bool Q1_PR_LoadProgsFromMemory(const byte *raw, size_t len)
{
    Q1_PR_Shutdown();

    if (!raw || len < sizeof(q1_dprograms_t)) {
        Com_EPrintf("Q1_PR_LoadProgs: file too small\n");
        return false;
    }

    uint16_t crc = CRC_Block(raw, len);

    byte *copy = Z_Mallocz(len + 16);
    memcpy(copy, raw, len);

    q1_dprograms_t *hdr = (q1_dprograms_t *)copy;
    int32_t *hdr_ints = (int32_t *)hdr;
    for (size_t i = 0; i < sizeof(q1_dprograms_t) / 4; i++) {
        hdr_ints[i] = (int32_t)LittleLong((uint32_t)hdr_ints[i]);
    }

    bool is_32bit = false;
    if (hdr->version == Q1_PROG_VERSION) {
        is_32bit = false;
    } else if (hdr->version == Q1_PROG_EXTENDEDVERSION) {
        /* FTE extended v7 header: 8 additional 32-bit fields (total 92 bytes) */
        if (len < sizeof(q1_dprograms_t) + 8 * 4) {
            Com_EPrintf("Q1_PR_LoadProgs: truncated v7 progs.dat header\n");
            Z_Free(copy);
            return false;
        }
        uint32_t blocks_compressed = RL32(copy + sizeof(q1_dprograms_t) + 6 * 4);
        int32_t secondary_ver = (int32_t)RL32(copy + sizeof(q1_dprograms_t) + 7 * 4);
        if (blocks_compressed != 0) {
            Com_EPrintf("Q1_PR_LoadProgs: compressed v7 progs.dat blocks (0x%x) not supported\n",
                        blocks_compressed);
            Z_Free(copy);
            return false;
        }
        if (secondary_ver == Q1_PROG_SECONDARYVERSION32) {
            is_32bit = true;
        } else if (secondary_ver == Q1_PROG_SECONDARYVERSION16) {
            is_32bit = false;
        } else {
            Com_EPrintf("Q1_PR_LoadProgs: unsupported v7 secondary version 0x%08x\n",
                        (uint32_t)secondary_ver);
            Z_Free(copy);
            return false;
        }
    } else {
        Com_EPrintf("Q1_PR_LoadProgs: unsupported progs.dat version %d (expected %d or %d)\n",
                    hdr->version, Q1_PROG_VERSION, Q1_PROG_EXTENDEDVERSION);
        Z_Free(copy);
        return false;
    }

    const bool is_hw_crc = (hdr->crc == (int32_t)HW_PROGS_V015_CRC ||
                            hdr->crc == (int32_t)HW_PROGS_V014_CRC ||
                            hdr->crc == (int32_t)HW_PROGS_V012_CRC ||
                            hdr->crc == (int32_t)HW_PROGS_V011_CRC ||
                            hdr->crc == (int32_t)HW_PROGS_V009_CRC);
    const bool is_hw = Com_GameIsHexenWorld() || is_hw_crc;
    const bool is_hexen2 = is_hw || Com_GameIsHexen2() ||
                           hdr->crc == H2_PROGHEADER_CRC_111 ||
                           hdr->crc == H2_PROGHEADER_CRC_MP ||
                           hdr->crc == H2_PROGHEADER_CRC_103;
    const bool is_qw = !is_hexen2 &&
                       (hdr->crc == (int32_t)QW_PROGHEADER_CRC ||
                        (Com_GameIsQW() && hdr->crc != Q1_PROGHEADER_CRC));

    if (is_hw) {
        if (!is_hw_crc &&
            hdr->crc != H2_PROGHEADER_CRC_111 &&
            hdr->crc != H2_PROGHEADER_CRC_MP &&
            hdr->crc != H2_PROGHEADER_CRC_103) {
            Com_WPrintf("Q1_PR_LoadProgs: HexenWorld hwprogs.dat CRC %d differs from standard 25203/61593/40218/48691/27922 (continuing)\n",
                        hdr->crc);
        }
    } else if (is_hexen2) {
        if (hdr->crc != H2_PROGHEADER_CRC_111 &&
            hdr->crc != H2_PROGHEADER_CRC_MP &&
            hdr->crc != H2_PROGHEADER_CRC_103) {
            Com_WPrintf("Q1_PR_LoadProgs: Hexen II progs.dat CRC %d differs from standard 38488/26905/14046 (continuing)\n",
                        hdr->crc);
        }
    } else if (is_qw) {
        if (hdr->crc != (int32_t)QW_PROGHEADER_CRC) {
            Com_WPrintf("Q1_PR_LoadProgs: QuakeWorld qwprogs.dat CRC %d differs from standard %u (continuing)\n",
                        hdr->crc, QW_PROGHEADER_CRC);
        }
    } else if (hdr->crc != Q1_PROGHEADER_CRC) {
        Com_WPrintf("Q1_PR_LoadProgs: progs.dat header CRC %d differs from standard %d (continuing)\n",
                    hdr->crc, Q1_PROGHEADER_CRC);
    }

    const size_t stmt_sz = is_32bit ? sizeof(q1_dstatement32_t) : sizeof(q1_dstatement_t);
    const size_t def_sz  = is_32bit ? sizeof(q1_ddef32_t)       : sizeof(q1_ddef_t);

    if (!Q1_CheckSection(hdr->ofs_statements, hdr->numstatements, stmt_sz, len) ||
        !Q1_CheckSection(hdr->ofs_globaldefs, hdr->numglobaldefs, def_sz, len) ||
        !Q1_CheckSection(hdr->ofs_fielddefs,  hdr->numfielddefs,  def_sz, len) ||
        !Q1_CheckSection(hdr->ofs_functions,  hdr->numfunctions,  sizeof(q1_dfunction_t), len) ||
        !Q1_CheckSection(hdr->ofs_strings,    hdr->numstrings,    1, len) ||
        !Q1_CheckSection(hdr->ofs_globals,    hdr->numglobals,    4, len)) {
        Com_EPrintf("Q1_PR_LoadProgs: section bounds out of range\n");
        Z_Free(copy);
        return false;
    }

    const bool relaxed_layout = is_hexen2 || is_qw;
    if (hdr->numglobals < (relaxed_layout ? 32 : (int32_t)(sizeof(q1_globalvars_t) / 4)) ||
        hdr->entityfields < (relaxed_layout ? 16 : (int32_t)(sizeof(q1_entvars_t) / 4)) ||
        hdr->entityfields > 16384 ||
        hdr->numfunctions < 1 || hdr->numstatements < 1) {
        Com_EPrintf("Q1_PR_LoadProgs: invalid global/entity field counts\n");
        Z_Free(copy);
        return false;
    }

    /* Normalize statements and defs into 32-bit internal arrays (handles both v6 and v7-32) */
    q1_dstatement32_t *stmts32 = Z_Malloc(sizeof(*stmts32) * (size_t)hdr->numstatements);
    q1_ddef32_t *gdefs32 = hdr->numglobaldefs > 0
                               ? Z_Malloc(sizeof(*gdefs32) * (size_t)hdr->numglobaldefs)
                               : NULL;
    q1_ddef32_t *fdefs32 = hdr->numfielddefs > 0
                               ? Z_Malloc(sizeof(*fdefs32) * (size_t)hdr->numfielddefs)
                               : NULL;

    if (is_32bit) {
        const byte *sp = copy + hdr->ofs_statements;
        for (int i = 0; i < hdr->numstatements; i++, sp += 16) {
            stmts32[i].op = RL32(sp + 0);
            stmts32[i].a  = (int32_t)RL32(sp + 4);
            stmts32[i].b  = (int32_t)RL32(sp + 8);
            stmts32[i].c  = (int32_t)RL32(sp + 12);
        }
        const byte *gp = copy + hdr->ofs_globaldefs;
        for (int i = 0; i < hdr->numglobaldefs; i++, gp += 12) {
            gdefs32[i].type   = RL32(gp + 0);
            gdefs32[i].ofs    = RL32(gp + 4);
            gdefs32[i].s_name = (int32_t)RL32(gp + 8);
        }
        const byte *fp = copy + hdr->ofs_fielddefs;
        for (int i = 0; i < hdr->numfielddefs; i++, fp += 12) {
            fdefs32[i].type   = RL32(fp + 0);
            fdefs32[i].ofs    = RL32(fp + 4);
            fdefs32[i].s_name = (int32_t)RL32(fp + 8);
        }
    } else {
        const byte *sp = copy + hdr->ofs_statements;
        for (int i = 0; i < hdr->numstatements; i++, sp += 8) {
            uint32_t op = RL16(sp + 0);
            stmts32[i].op = op;
            /* Preserve signed jump offsets on branch/switch opcodes; unsigned indices otherwise */
            if (op == Q1_OP_GOTO) {
                stmts32[i].a = (int16_t)RL16(sp + 2);
                stmts32[i].b = (int32_t)RL16(sp + 4);
                stmts32[i].c = (int32_t)RL16(sp + 6);
            } else if (op == Q1_OP_IF || op == Q1_OP_IFNOT ||
                       op == Q1_OP_IF_S || op == Q1_OP_IFNOT_S ||
                       op == Q1_OP_IF_F || op == Q1_OP_IFNOT_F ||
                       (op >= Q1_OP_SWITCH_F && op <= Q1_OP_SWITCH_FNC) ||
                       op == Q1_OP_SWITCH_I || op == Q1_OP_CASE) {
                stmts32[i].a = (int32_t)RL16(sp + 2);
                stmts32[i].b = (int16_t)RL16(sp + 4);
                stmts32[i].c = (int32_t)RL16(sp + 6);
            } else if (op == Q1_OP_CASERANGE) {
                stmts32[i].a = (int32_t)RL16(sp + 2);
                stmts32[i].b = (int32_t)RL16(sp + 4);
                stmts32[i].c = (int16_t)RL16(sp + 6);
            } else {
                stmts32[i].a = (int32_t)RL16(sp + 2);
                stmts32[i].b = (int32_t)RL16(sp + 4);
                stmts32[i].c = (int32_t)RL16(sp + 6);
            }
        }
        const byte *gp = copy + hdr->ofs_globaldefs;
        for (int i = 0; i < hdr->numglobaldefs; i++, gp += 8) {
            gdefs32[i].type   = RL16(gp + 0);
            gdefs32[i].ofs    = RL16(gp + 2);
            gdefs32[i].s_name = (int32_t)RL32(gp + 4);
        }
        const byte *fp = copy + hdr->ofs_fielddefs;
        for (int i = 0; i < hdr->numfielddefs; i++, fp += 8) {
            fdefs32[i].type   = RL16(fp + 0);
            fdefs32[i].ofs    = RL16(fp + 2);
            fdefs32[i].s_name = (int32_t)RL32(fp + 4);
        }
    }

    q1_pr.progs = hdr;
    q1_pr.crc = crc;
    q1_pr.is_32bit = is_32bit;
    q1_pr.is_hexen2 = is_hexen2;
    q1_pr.is_qw = is_qw;
    q1_pr.is_hw = is_hw;
    q1_pr.functions = (q1_dfunction_t *)(copy + hdr->ofs_functions);
    q1_pr.strings = (char *)(copy + hdr->ofs_strings);
    q1_pr.strings_size = hdr->numstrings;
    q1_pr.globaldefs = gdefs32;
    q1_pr.fielddefs = fdefs32;
    q1_pr.statements = stmts32;
    q1_pr.global_struct = (q1_globalvars_t *)(copy + hdr->ofs_globals);
    q1_pr.globals = (float *)(copy + hdr->ofs_globals);

    // Ensure strings lump is NUL-terminated at end
    if (q1_pr.strings_size > 0) {
        q1_pr.strings[q1_pr.strings_size - 1] = '\0';
    }

    // Round edict_size up to next power of 2 so PROG_TO_EDICT / NUM_FOR_EDICT use bitmask/shift instead of idiv.
    size_t raw_ed_sz = offsetof(q1_edict_t, v) + (size_t)hdr->entityfields * 4;
    uint32_t pow2_sz = Q_npot32((uint32_t)((raw_ed_sz + 7) & ~((size_t)7)));
    if (pow2_sz < 64u) pow2_sz = 64u;
    q1_pr.edict_size = (int)pow2_sz;
    q1_pr.edict_mask = pow2_sz - 1u;
    uint32_t shift = 0;
    while ((1u << shift) < pow2_sz) shift++;
    q1_pr.edict_shift = shift;

#if USE_BIG_ENDIAN
    for (int i = 0; i < hdr->numfunctions; i++) {
        q1_pr.functions[i].first_statement = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].first_statement);
        q1_pr.functions[i].parm_start      = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].parm_start);
        q1_pr.functions[i].s_name          = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].s_name);
        q1_pr.functions[i].s_file          = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].s_file);
        q1_pr.functions[i].numparms        = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].numparms);
        q1_pr.functions[i].locals          = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].locals);
    }
    for (int i = 0; i < hdr->numglobals; i++) {
        ((int32_t *)q1_pr.globals)[i] = (int32_t)LittleLong(((uint32_t *)q1_pr.globals)[i]);
    }
#endif

    Q1_PR_BuildSymbolHashes();

    if (is_hexen2) {
        // Normalize HexenC calling convention (OP_CALL1..8 pass inline b/c -> PARM0/PARM1)
        // and HexenC RAND0..RANDV2 default destination (c==0 -> OFS_RETURN).
        for (int i = 0; i < hdr->numstatements; i++) {
            uint32_t op = q1_pr.statements[i].op;
            if (op >= Q1_OP_CALL1 && op <= Q1_OP_CALL8) {
                q1_pr.statements[i].op = H2_OP_CALL1H + (op - Q1_OP_CALL1);
            } else if (op >= Q1_OP_RAND0 && op <= Q1_OP_RANDV2 && q1_pr.statements[i].c == 0) {
                q1_pr.statements[i].c = Q1_OFS_RETURN;
            }
        }
        H2_PR_RemapFields();
        H2_PR_BindSymbols();
    } else if (is_qw) {
        // Remap QuakeWorld qwprogs.dat entity fields (shifting lastruntime out of canonical q1_entvars_t)
        // and bind qw_globalvars_t shadow sync so all shared Q1 physics/world/builtins work natively.
        H2_PR_RemapFields();
        H2_PR_BindSymbols();
    }

    // Validate whether all statement non-jump operand indices are within [0, numglobals)
    // (including 3-slot vector head-room on vector ops) so the VM hot loop can skip bounds checks/insn.
    bool all_valid = (hdr->numglobals >= 4);
    if (all_valid) {
        uint32_t ng = (uint32_t)hdr->numglobals;
        for (int i = 0; i < hdr->numstatements; i++) {
            const q1_dstatement32_t *st = &q1_pr.statements[i];
            uint32_t op = st->op;
            uint32_t wa = 1u, wb = 1u, wc = 1u;
            if (op == Q1_OP_GOTO) {
                wa = 0u;
            }
            if (op == Q1_OP_IF || op == Q1_OP_IFNOT ||
                op == Q1_OP_IF_S || op == Q1_OP_IFNOT_S ||
                op == Q1_OP_IF_F || op == Q1_OP_IFNOT_F ||
                (op >= Q1_OP_SWITCH_F && op <= Q1_OP_SWITCH_FNC) ||
                op == Q1_OP_SWITCH_I || op == Q1_OP_CASE) {
                wb = 0u;
            }
            if (op == Q1_OP_CASERANGE) {
                wc = 0u;
            }
            switch (op) {
            case Q1_OP_ADD_V:
            case Q1_OP_SUB_V:
            case Q1_OP_RANDV2:
                wa = 3u; wb = 3u; wc = 3u; break;
            case Q1_OP_MUL_V:
            case Q1_OP_EQ_V:
            case Q1_OP_NE_V:
            case Q1_OP_STORE_V:
            case Q1_OP_ADDSTORE_V:
            case Q1_OP_SUBSTORE_V:
                wa = 3u; wb = 3u; break;
            case Q1_OP_MUL_FV:
            case Q1_OP_MUL_IV:
                wb = 3u; wc = 3u; break;
            case Q1_OP_MUL_VF:
            case Q1_OP_MUL_VI:
            case Q1_OP_DIV_VF:
            case Q1_OP_RANDV1:
                wa = 3u; wc = 3u; break;
            case Q1_OP_NOT_V:
            case Q1_OP_STOREP_V:
            case Q1_OP_ADDSTOREP_V:
            case Q1_OP_SUBSTOREP_V:
            case Q1_OP_SWITCH_V:
            case Q1_OP_CASE:
                wa = 3u; break;
            case Q1_OP_MULSTORE_VF:
                wb = 3u; break;
            case Q1_OP_LOAD_V:
            case Q1_OP_RANDV0:
                wc = 3u; break;
            default:
                break;
            }
            if (wa && ((uint32_t)st->a >= ng || ng - (uint32_t)st->a < wa)) { all_valid = false; break; }
            if (wb && ((uint32_t)st->b >= ng || ng - (uint32_t)st->b < wb)) { all_valid = false; break; }
            if (wc && ((uint32_t)st->c >= ng || ng - (uint32_t)st->c < wc)) { all_valid = false; break; }
        }
    }
    q1_pr.operands_validated = all_valid;

    // Probe optional mod fields & callbacks
    q1_ddef32_t *f_alpha      = Q1_ED_FindField("alpha");
    q1_ddef32_t *f_scale      = Q1_ED_FindField("scale");
    q1_ddef32_t *f_items2     = Q1_ED_FindField("items2");
    q1_ddef32_t *f_colormod   = Q1_ED_FindField("colormod");
    q1_ddef32_t *f_glow_size  = Q1_ED_FindField("glow_size");
    q1_ddef32_t *f_glow_color = Q1_ED_FindField("glow_color");
    q1_ddef32_t *f_gravity    = Q1_ED_FindField("gravity");
    q1_ddef32_t *f_modelflags = Q1_ED_FindField("modelflags");
    q1_ddef32_t *f_pitch_spd  = Q1_ED_FindField("pitch_speed");
    q1_ddef32_t *f_weaponskin = Q1_ED_FindField("weaponskin");
    q1_ddef32_t *f_maxspeed   = Q1_ED_FindField("maxspeed");
    q1_ddef32_t *f_lastrun    = Q1_ED_FindField("lastruntime");
    q1_pr.ofs_alpha      = f_alpha      ? (int)f_alpha->ofs      : -1;
    q1_pr.ofs_scale      = f_scale      ? (int)f_scale->ofs      : -1;
    q1_pr.ofs_items2     = f_items2     ? (int)f_items2->ofs     : -1;
    q1_pr.ofs_colormod   = f_colormod   ? (int)f_colormod->ofs   : -1;
    q1_pr.ofs_glow_size  = f_glow_size  ? (int)f_glow_size->ofs  : -1;
    q1_pr.ofs_glow_color = f_glow_color ? (int)f_glow_color->ofs : -1;
    q1_pr.ofs_gravity    = f_gravity    ? (int)f_gravity->ofs    : -1;
    q1_pr.ofs_modelflags = f_modelflags ? (int)f_modelflags->ofs : -1;
    q1_pr.ofs_pitch_speed = f_pitch_spd ? (int)f_pitch_spd->ofs  : -1;
    q1_pr.ofs_weaponskin = f_weaponskin ? (int)f_weaponskin->ofs : -1;
    q1_pr.ofs_maxspeed   = f_maxspeed   ? (int)f_maxspeed->ofs   : -1;
    q1_pr.ofs_lastruntime = f_lastrun   ? (int)f_lastrun->ofs    : -1;

    q1_dfunction_t *fn_pcc = Q1_ED_FindFunction("SV_ParseClientCommand");
    q1_pr.fn_SV_ParseClientCommand = fn_pcc ? (q1_func_t)(fn_pcc - q1_pr.functions) : 0;
    q1_pr.fn_SpectatorConnect      = H2_FindFuncIdx("SpectatorConnect");
    q1_pr.fn_SpectatorThink        = H2_FindFuncIdx("SpectatorThink");
    q1_pr.fn_SpectatorDisconnect   = H2_FindFuncIdx("SpectatorDisconnect");

    /* Pre-resolve active builtin dispatch table once per progs load */
    {
        int n = 0;
        bool has_sync = false;
        if (q1_pr.is_hw || Com_GameIsHexenWorld()) {
            n = max(hw_pr_numbuiltins, h2_pr_numbuiltins);
            has_sync = true;
        } else if (q1_pr.is_hexen2) {
            n = h2_pr_numbuiltins;
            has_sync = true;
        } else if (q1_pr.is_qw || Com_GameIsQW()) {
            n = max(qw_pr_numbuiltins, q1_pr_numbuiltins);
            has_sync = q1_pr.is_qw;
        } else {
            n = q1_pr_numbuiltins;
            has_sync = false;
        }
        if (n > 0) {
            q1_pr.active_builtins = Z_Mallocz((size_t)n * sizeof(q1_builtin_t));
            if (has_sync) {
                q1_pr.active_builtin_sync = Z_Mallocz((size_t)n);
            }
            for (int bi = 0; bi < n; bi++) {
                q1_builtin_t fn = NULL;
                if (q1_pr.is_hw || Com_GameIsHexenWorld()) {
                    fn = (bi < hw_pr_numbuiltins) ? hw_pr_builtins[bi] : NULL;
                    if (!fn && bi < h2_pr_numbuiltins)
                        fn = h2_pr_builtins[bi];
                } else if (q1_pr.is_hexen2) {
                    fn = h2_pr_builtins[bi];
                } else if (q1_pr.is_qw || Com_GameIsQW()) {
                    fn = (bi < qw_pr_numbuiltins) ? qw_pr_builtins[bi] : NULL;
                    if (!fn)
                        fn = Q1_PR_GetCoreBuiltin(bi);
                } else {
                    fn = q1_pr_builtins[bi];
                }
                q1_pr.active_builtins[bi] = fn;
                if (has_sync && H2_BuiltinNeedsGlobalSync(bi, q1_pr.is_hw || Com_GameIsHexenWorld())) {
                    q1_pr.active_builtin_sync[bi] = 1;
                }
            }
            q1_pr.active_numbuiltins = n;
            q1_pr.active_has_sync = has_sync;
        }
    }

    Com_DPrintf("Q1_PR_LoadProgs: loaded v%d%s (%d stmts, %d funcs, %d globals, %d entityfields, edict=%d B)\n",
                hdr->version, is_32bit ? " (32-bit)" : "",
                hdr->numstatements, hdr->numfunctions, hdr->numglobals,
                hdr->entityfields, q1_pr.edict_size);
    return true;
}

bool Q1_PR_LoadProgs(const char *filename)
{
    byte *raw = NULL;
    int len = FS_LoadFile(filename ? filename : "progs.dat", (void **)&raw);
    if (!raw || len <= 0) {
        Com_EPrintf("Q1_PR_LoadProgs: couldn't load %s (%s)\n",
                    filename ? filename : "progs.dat", Q_ErrorString(len));
        return false;
    }
    bool ok = Q1_PR_LoadProgsFromMemory(raw, (size_t)len);
    FS_FreeFile(raw);
    return ok;
}

/* =========================================================================
 * Entity / Global parsing & formatting (BSP ent lump & retail .sav)
 * ========================================================================= */

static const char *Q1_ParseToken(const char *data, char *token, size_t max_len)
{
    size_t len = 0;
    token[0] = '\0';
    if (!data) return NULL;

skipwhite:
    while ((unsigned char)*data <= ' ') {
        if (*data == '\0') return NULL;
        data++;
    }
    // Skip // comments
    if (data[0] == '/' && data[1] == '/') {
        while (*data && *data != '\n') data++;
        goto skipwhite;
    }
    // Quoted string
    if (*data == '"') {
        data++;
        while (*data && *data != '"') {
            if (len + 1 < max_len) token[len++] = *data;
            data++;
        }
        if (*data == '"') data++;
        token[len] = '\0';
        return data;
    }
    // Single punctuation characters
    if (*data == '{' || *data == '}' || *data == '(' || *data == ')' || *data == '\'' || *data == ':') {
        if (max_len > 1) {
            token[0] = *data;
            token[1] = '\0';
        }
        return data + 1;
    }
    // Regular token
    while ((unsigned char)*data > ' ' &&
           *data != '{' && *data != '}' && *data != '(' && *data != ')' &&
           *data != '\'' && *data != ':') {
        if (len + 1 < max_len) token[len++] = *data;
        data++;
    }
    token[len] = '\0';
    return data;
}

bool Q1_ED_ParseEpair(void *base, const q1_ddef32_t *key, const char *s)
{
    if (!base || !key || !s || !q1_pr.progs) return false;
    const int type = key->type & ~Q1_DEF_SAVEGLOBAL;
    const uint32_t slots = (type == Q1_EV_VECTOR) ? 3u : 1u;
    const uint32_t limit = (base == (void *)q1_pr.globals)
        ? (uint32_t)q1_pr.progs->numglobals
        : (uint32_t)q1_pr.progs->entityfields;
    if ((uint32_t)key->ofs >= limit || limit - (uint32_t)key->ofs < slots) {
        return false;
    }
    q1_eval_t *d = (q1_eval_t *)((int32_t *)base + key->ofs);

    switch (type) {
    case Q1_EV_STRING:
        d->string = Q1_PR_NewString(s);
        return true;

    case Q1_EV_FLOAT:
        d->_float = (float)atof(s);
        return true;

    case Q1_EV_VECTOR: {
        char buf[128];
        Q_strlcpy(buf, s, sizeof(buf));
        char *p = buf;
        for (int i = 0; i < 3; i++) {
            while (*p == ' ' || *p == '\t') p++;
            char *end = p;
            d->vector[i] = (float)strtod(p, &end);
            if (end == p) {
                d->vector[i] = 0.0f;
            }
            p = end;
        }
        return true;
    }

    case Q1_EV_ENTITY: {
        int entnum = atoi(s);
        if (entnum < 0 || entnum >= q1_sv.max_edicts) entnum = 0;
        d->edict = Q1_EDICT_TO_PROG(Q1_EDICT_NUM(entnum));
        return true;
    }

    case Q1_EV_FIELD: {
        q1_ddef32_t *def = Q1_ED_FindField(s);
        if (!def) {
            Com_DPrintf("Q1_ED_ParseEpair: can't find field %s\n", s);
            return false;
        }
        d->_int = (int32_t)def->ofs;
        return true;
    }

    case Q1_EV_FUNCTION: {
        q1_dfunction_t *func = Q1_ED_FindFunction(s);
        if (!func) {
            Com_DPrintf("Q1_ED_ParseEpair: can't find function %s\n", s);
            return false;
        }
        d->function = (q1_func_t)(func - q1_pr.functions);
        return true;
    }

    default:
        return true;
    }
}

const char *Q1_ED_ParseEdict(const char *data, q1_edict_t *ent)
{
    char keyname[256];
    char token[1024];
    bool anglehack = false;
    bool init = false;

    if (ent != Q1_EDICT_NUM(0)) {
        Q1_ED_ClearEdict(ent);
    }

    while (1) {
        data = Q1_ParseToken(data, token, sizeof(token));
        if (!data) {
            Com_Error(ERR_DROP, "Q1_ED_ParseEdict: EOF without closing brace");
        }
        if (token[0] == '}') {
            break;
        }

        anglehack = false;
        if (!strcmp(token, "angle")) {
            Q_strlcpy(keyname, "angles", sizeof(keyname));
            anglehack = true;
        } else if (!strcmp(token, "light")) {
            Q_strlcpy(keyname, "light_lev", sizeof(keyname));
        } else {
            Q_strlcpy(keyname, token, sizeof(keyname));
        }

        // Trim trailing whitespace on keyname (some Q1 maps have trailing spaces)
        size_t n = strlen(keyname);
        while (n > 0 && keyname[n - 1] == ' ') {
            keyname[--n] = '\0';
        }

        data = Q1_ParseToken(data, token, sizeof(token));
        if (!data) {
            Com_Error(ERR_DROP, "Q1_ED_ParseEdict: EOF without closing brace");
        }
        if (token[0] == '}') {
            Com_Error(ERR_DROP, "Q1_ED_ParseEdict: closing brace without data");
        }

        init = true;

        // Ignore editor-only keys starting with '_'
        if (keyname[0] == '_') {
            continue;
        }

        q1_ddef32_t *key = Q1_ED_FindField(keyname);
        if (!key) {
            // Optional FitzQuake/RMQ/mod map fields (alpha, scale)
            if (!strcmp(keyname, "alpha")) {
                float a = (float)atof(token);
                if (a > 0.0f && a < 1.0f) {
                    ent->alpha = (byte)Q_clip((int)(a * 254.0f + 1.0f), 1, 255);
                }
            } else if (!strcmp(keyname, "scale")) {
                float s = (float)atof(token);
                if (s > 0.0f && fabsf(s - 1.0f) > 0.01f) {
                    ent->scale = (byte)Q_clip((int)roundf(s * 16.0f), 1, 255);
                }
            }
            continue;
        }

        if (anglehack) {
            char temp[64];
            Q_snprintf(temp, sizeof(temp), "0 %s 0", token);
            Q_strlcpy(token, temp, sizeof(token));
        }

        Q1_ED_ParseEpair(&ent->v, key, token);
    }

    if (!init) {
        ent->free = true;
    }

    return data;
}

const char *Q1_ED_ParseGlobals(const char *data)
{
    char keyname[256];
    char token[1024];

    while (1) {
        data = Q1_ParseToken(data, token, sizeof(token));
        if (!data) {
            Com_Error(ERR_DROP, "Q1_ED_ParseGlobals: EOF without closing brace");
        }
        if (token[0] == '}') {
            if (q1_pr.is_hexen2 || q1_pr.is_qw) {
                Q1_PR_SyncH2GlobalsOut();
            }
            return data;
        }
        Q_strlcpy(keyname, token, sizeof(keyname));

        data = Q1_ParseToken(data, token, sizeof(token));
        if (!data || token[0] == '}') {
            Com_Error(ERR_DROP, "Q1_ED_ParseGlobals: unexpected EOF or brace");
        }

        q1_ddef32_t *key = Q1_ED_FindGlobal(keyname);
        if (!key) {
            Com_DPrintf("Q1_ED_ParseGlobals: '%s' is not a global\n", keyname);
            continue;
        }
        Q1_ED_ParseEpair(q1_pr.globals, key, token);
    }
}

bool Q1_ApplyMapFixToEdict(const char *mapname, uint16_t ent_crc,
                           bool map_fixes_enabled,
                           const char *classname, const char *targetname,
                           float *sounds, vec3_t origin)
{
    if (!map_fixes_enabled || !mapname || !mapname[0] || !classname || !classname[0]) {
        return false;
    }

    /* Retail dm2.bsp ("Claustrophobopolis") omitted worldspawn.sounds = 5 during compile. */
    if (!Q_stricmp(mapname, "dm2") && ent_crc == Q1_MAPFIX_CRC_DM2) {
        if (!Q_stricmp(classname, "worldspawn") && sounds && *sounds == 0.0f) {
            *sounds = 5.0f;
            return true;
        }
        return false;
    }

    /* Retail e4m7.bsp ("Azure Agony") places zombie info_teleport_destination entities
     * t80/t81/t82 too close to the ceiling (info_teleport_destination adds +27u Z),
     * wedging zombies against the ceiling instead of letting them drop into the water pits. */
    if (!Q_stricmp(mapname, "e4m7") && ent_crc == Q1_MAPFIX_CRC_E4M7) {
        if (!Q_stricmp(classname, "info_teleport_destination") &&
            targetname && origin &&
            (!strcmp(targetname, "t80") || !strcmp(targetname, "t81") || !strcmp(targetname, "t82"))) {
            origin[2] -= 4.0f;
            return true;
        }
        return false;
    }

    return false;
}

void Q1_ED_LoadFromFile(const char *data)
{
    char token[1024];
    q1_edict_t *ent = NULL;
    int inhibit = 0;
    int map_fixes_applied = 0;

    cvar_t *sv_map_fixes_cv = Cvar_FindVar("sv_map_fixes");
    const bool map_fixes_enabled = (sv_map_fixes_cv && sv_map_fixes_cv->integer != 0);
    const uint16_t ent_crc = (data && data[0])
                                 ? CRC_Block((const byte *)data, strlen(data))
                                 : 0u;

    q1_pr.global_struct->time = (float)q1_sv.time;

    while (1) {
        data = Q1_ParseToken(data, token, sizeof(token));
        if (!data) {
            break;
        }
        if (token[0] != '{') {
            Com_Error(ERR_DROP, "Q1_ED_LoadFromFile: found '%s' when expecting '{'", token);
        }

        if (!ent) {
            ent = Q1_EDICT_NUM(0);
        } else {
            ent = Q1_ED_Alloc();
        }

        data = Q1_ED_ParseEdict(data, ent);

        // Remove entities inhibited by skill / deathmatch
        if (ent != Q1_EDICT_NUM(0)) {
            int sf = (int)ent->v.spawnflags;
            if (q1_deathmatch && q1_deathmatch->value) {
                if (sf & Q1_SPAWNFLAG_NOT_DEATHMATCH) {
                    Q1_ED_Free(ent);
                    inhibit++;
                    continue;
                }
            } else {
                int sk = q1_sv.current_skill_latched
                             ? q1_sv.current_skill
                             : (q1_skill ? q1_skill->integer : 1);
                if ((sk == 0 && (sf & Q1_SPAWNFLAG_NOT_EASY)) ||
                    (sk == 1 && (sf & Q1_SPAWNFLAG_NOT_MEDIUM)) ||
                    (sk >= 2 && (sf & Q1_SPAWNFLAG_NOT_HARD))) {
                    Q1_ED_Free(ent);
                    inhibit++;
                    continue;
                }
            }
        }

        // Retail Quake 1 quirk: clear skill/dm bits from spawnflags before spawn func
        ent->v.spawnflags = (float)((int)ent->v.spawnflags &
            ~(Q1_SPAWNFLAG_NOT_EASY | Q1_SPAWNFLAG_NOT_MEDIUM |
              Q1_SPAWNFLAG_NOT_HARD | Q1_SPAWNFLAG_NOT_DEATHMATCH));

        const char *classname = Q1_PR_GetString(ent->v.classname);
        if (!classname || !classname[0]) {
            Q1_ED_Free(ent);
            continue;
        }

        if (map_fixes_enabled &&
            Q1_ApplyMapFixToEdict(q1_sv.name, ent_crc, true, classname,
                                  Q1_PR_GetString(ent->v.targetname),
                                  &ent->v.sounds, ent->v.origin)) {
            map_fixes_applied++;
        }

        q1_dfunction_t *func = Q1_ED_FindFunction(classname);
        if (!func) {
            Com_DPrintf("No spawn function for '%s'\n", classname);
            Q1_ED_Free(ent);
            continue;
        }

        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);
        Q1_PR_ExecuteProgram((q1_func_t)(func - q1_pr.functions));
    }

    if (map_fixes_applied > 0) {
        Com_Printf("Q1: applied %d built-in sv_map_fixes patch(es) to %s (crc=%04x)\n",
                   map_fixes_applied, q1_sv.name, (unsigned)ent_crc);
    }
    Com_DPrintf("Q1_ED_LoadFromFile: %d entities inhibited, %d active edicts\n",
                inhibit, q1_sv.num_edicts);
}

static const char *Q1_PR_UglyValueString(int type, const q1_eval_t *val, char *buf, size_t sz)
{
    type &= ~Q1_DEF_SAVEGLOBAL;
    switch (type) {
    case Q1_EV_STRING:
        Q_snprintf(buf, sz, "%s", Q1_PR_GetString(val->string));
        break;
    case Q1_EV_ENTITY:
        Q_snprintf(buf, sz, "%d", Q1_NUM_FOR_EDICT(Q1_PROG_TO_EDICT(val->edict)));
        break;
    case Q1_EV_FUNCTION:
        if (val->function >= 0 && val->function < q1_pr.progs->numfunctions) {
            Q_snprintf(buf, sz, "%s", Q1_PR_GetString(q1_pr.functions[val->function].s_name));
        } else {
            buf[0] = '\0';
        }
        break;
    case Q1_EV_FIELD: {
        const char *fname = "";
        for (int i = 0; i < q1_pr.progs->numfielddefs; i++) {
            if (q1_pr.fielddefs[i].ofs == val->_int) {
                fname = Q1_PR_GetString(q1_pr.fielddefs[i].s_name);
                break;
            }
        }
        Q_snprintf(buf, sz, "%s", fname);
        break;
    }
    case Q1_EV_VOID:
        Q_strlcpy(buf, "void", sz);
        break;
    case Q1_EV_FLOAT:
        Q_snprintf(buf, sz, "%.9g", val->_float);
        break;
    case Q1_EV_VECTOR:
        Q_snprintf(buf, sz, "%.9g %.9g %.9g", val->vector[0], val->vector[1], val->vector[2]);
        break;
    default:
        buf[0] = '\0';
        break;
    }
    return buf;
}

void Q1_ED_WriteGlobals(qhandle_t f)
{
    char valbuf[512];
    if (q1_pr.is_hexen2 || q1_pr.is_qw) {
        Q1_PR_SyncH2GlobalsIn();
    }
    FS_FPrintf(f, "{\n");
    for (int i = 0; i < q1_pr.progs->numglobaldefs; i++) {
        q1_ddef32_t *def = &q1_pr.globaldefs[i];
        int type = def->type;
        if (!(type & Q1_DEF_SAVEGLOBAL)) continue;
        type &= ~Q1_DEF_SAVEGLOBAL;
        if (type != Q1_EV_STRING && type != Q1_EV_FLOAT && type != Q1_EV_ENTITY) continue;
        if ((uint32_t)def->ofs >= (uint32_t)q1_pr.progs->numglobals) continue;

        const char *name = Q1_PR_GetString(def->s_name);
        const q1_eval_t *v = (const q1_eval_t *)&q1_pr.globals[def->ofs];
        FS_FPrintf(f, "\"%s\" \"%s\"\n", name, Q1_PR_UglyValueString(type, v, valbuf, sizeof(valbuf)));
    }
    FS_FPrintf(f, "}\n");
}

void Q1_ED_Write(qhandle_t f, q1_edict_t *ed)
{
    char valbuf[512];
    FS_FPrintf(f, "{\n");
    if (!ed->free) {
        for (int i = 1; i < q1_pr.progs->numfielddefs; i++) {
            q1_ddef32_t *d = &q1_pr.fielddefs[i];
            const char *name = Q1_PR_GetString(d->s_name);
            size_t nlen = strlen(name);
            if (nlen >= 2 && name[nlen - 2] == '_') {
                continue; // skip vector _x/_y/_z aliases
            }
            int type = d->type & ~Q1_DEF_SAVEGLOBAL;
            int count = (type == Q1_EV_VECTOR) ? 3 : 1;
            if ((uint32_t)d->ofs >= (uint32_t)q1_pr.progs->entityfields ||
                (uint32_t)q1_pr.progs->entityfields - (uint32_t)d->ofs < (uint32_t)count) {
                continue;
            }
            const int32_t *v = (const int32_t *)&ed->v + d->ofs;
            bool nonzero = false;
            for (int k = 0; k < count; k++) {
                if (v[k]) {
                    nonzero = true;
                    break;
                }
            }
            if (!nonzero) continue;
            FS_FPrintf(f, "\"%s\" \"%s\"\n", name,
                       Q1_PR_UglyValueString(type, (const q1_eval_t *)v, valbuf, sizeof(valbuf)));
        }
    }
    FS_FPrintf(f, "}\n");
}

void Q1_ED_Print(q1_edict_t *ed)
{
    char valbuf[256];
    if (ed->free) {
        Com_Printf("FREE\n");
        return;
    }
    Com_Printf("\nEDICT %d:\n", Q1_NUM_FOR_EDICT(ed));
    for (int i = 1; i < q1_pr.progs->numfielddefs; i++) {
        q1_ddef32_t *d = &q1_pr.fielddefs[i];
        const char *name = Q1_PR_GetString(d->s_name);
        size_t nlen = strlen(name);
        if (nlen >= 2 && name[nlen - 2] == '_') continue;
        int type = d->type & ~Q1_DEF_SAVEGLOBAL;
        int count = (type == Q1_EV_VECTOR) ? 3 : 1;
        if ((uint32_t)d->ofs >= (uint32_t)q1_pr.progs->entityfields ||
            (uint32_t)q1_pr.progs->entityfields - (uint32_t)d->ofs < (uint32_t)count) {
            continue;
        }
        const int32_t *v = (const int32_t *)&ed->v + d->ofs;
        bool nonzero = false;
        for (int k = 0; k < count; k++) if (v[k]) nonzero = true;
        if (!nonzero) continue;
        Com_Printf("%-15s %s\n", name, Q1_PR_UglyValueString(type, (const q1_eval_t *)v, valbuf, sizeof(valbuf)));
    }
}

/* =========================================================================
 * QuakeC VM Execution Engine (67 opcodes, bounds-checked, 64-bit clean)
 * ========================================================================= */

void Q1_PR_RunError(const char *fmt, ...)
{
    va_list args;
    char msg[1024];

    va_start(args, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    const char *fname = q1_pr.xfunction ? Q1_PR_GetString(q1_pr.xfunction->s_name) : "<none>";
    Com_EPrintf("QuakeC RunError in %s (stmt %d): %s\n", fname, q1_pr.xstatement, msg);
    q1_pr.depth = 0;
    q1_pr.localstack_used = 0;
    Com_Error(ERR_DROP, "QuakeC error: %s", msg);
}

static int Q1_PR_EnterFunction(q1_dfunction_t *f)
{
    if (q1_pr.depth >= Q1_MAX_STACK_DEPTH) {
        Q1_PR_RunError("stack overflow");
    }
    q1_pr.stack[q1_pr.depth].s = q1_pr.xstatement;
    q1_pr.stack[q1_pr.depth].f = q1_pr.xfunction;
    q1_pr.depth++;

    int c = f->locals;
    if (c < 0 || q1_pr.localstack_used + c > Q1_LOCALSTACK_SIZE) {
        Q1_PR_RunError("locals stack overflow");
    }
    if (f->parm_start < 0 || f->parm_start + c > q1_pr.progs->numglobals) {
        Q1_PR_RunError("function locals out of globals range");
    }

    if (c > 0) {
        memcpy(&q1_pr.localstack[q1_pr.localstack_used],
               &((const int32_t *)q1_pr.globals)[f->parm_start],
               (size_t)c * sizeof(int32_t));
        q1_pr.localstack_used += c;
    }

    int o = f->parm_start;
    for (int i = 0; i < f->numparms && i < Q1_MAX_PARMS; i++) {
        int psz = f->parm_size[i];
        if (psz < 0 || psz > 3 || o < 0 ||
            o > q1_pr.progs->numglobals - psz ||
            Q1_OFS_PARM0 + i * 3 + psz > q1_pr.progs->numglobals) {
            Q1_PR_RunError("function parameter size out of bounds");
        }
        for (int j = 0; j < psz; j++) {
            ((int32_t *)q1_pr.globals)[o++] = ((int32_t *)q1_pr.globals)[Q1_OFS_PARM0 + i * 3 + j];
        }
    }

    q1_pr.xfunction = f;
    return f->first_statement - 1;
}

static int Q1_PR_LeaveFunction(void)
{
    if (q1_pr.depth <= 0) {
        Q1_PR_RunError("stack underflow");
    }
    int c = q1_pr.xfunction->locals;
    q1_pr.localstack_used -= c;
    if (q1_pr.localstack_used < 0) {
        Q1_PR_RunError("locals stack underflow");
    }
    if (c > 0) {
        memcpy(&((int32_t *)q1_pr.globals)[q1_pr.xfunction->parm_start],
               &q1_pr.localstack[q1_pr.localstack_used],
               (size_t)c * sizeof(int32_t));
    }

    q1_pr.depth--;
    q1_pr.xfunction = q1_pr.stack[q1_pr.depth].f;
    return q1_pr.stack[q1_pr.depth].s;
}

static inline bool H2_BuiltinNeedsGlobalSync(int idx, bool is_hw)
{
    switch (idx) {
    case 0:   /* ignore */
    case 7:   /* random */
    case 9:   /* normalize */
    case 12:  /* vlen */
    case 13:  /* vectoyaw */
    case 26:  /* ftos */
    case 27:  /* vtos */
    case 36:  /* rint */
    case 37:  /* floor */
    case 38:  /* ceil */
    case 39:  /* ignore */
    case 43:  /* fabs */
    case 45:  /* cvar */
    case 50:  /* vhlen */
    case 51:  /* vectoangles */
    case 61:  /* cos */
    case 62:  /* sin */
    case 71:  /* lightstylevalue */
    case 84:  /* sqrt */
    case 91:  /* concatv */
    case 92:  /* getstring */
        return false;
    case 107: /* H2 ignore (HW multieffect) */
    case 108: /* H2 ignore (HW getmeid) */
    case 109: /* H2 strhash (HW weapon_sound) */
    case 111: case 112: case 113: case 114: case 115:
        return is_hw;
    default:
        return true;
    }
}

void Q1_PR_ExecuteProgram(q1_func_t fnum)
{
    if (!q1_pr.progs) {
        return;
    }
    if (!fnum || fnum < 0 || fnum >= q1_pr.progs->numfunctions) {
        if (q1_pr.global_struct->self) {
            Q1_ED_Print(Q1_PROG_TO_EDICT(q1_pr.global_struct->self));
        }
        Q1_PR_RunError("NULL or invalid function %d", fnum);
    }

    if (q1_pr.is_hexen2 || q1_pr.is_qw) {
        Q1_PR_SyncH2GlobalsIn();
    }

    q1_dfunction_t *f = &q1_pr.functions[fnum];
    int runaway = Q1_PR_RUNAWAY_LIMIT;
    int exitdepth = q1_pr.depth;
    int s = Q1_PR_EnterFunction(f);
    int local_profile = 0;

    const int numglobals = q1_pr.progs->numglobals;
    const int numstatements = q1_pr.progs->numstatements;
    const int entityfields = q1_pr.progs->entityfields;
    const int numfunctions = q1_pr.progs->numfunctions;
    const q1_dstatement32_t *const statements = q1_pr.statements;
    float *const globals = q1_pr.globals;
    const bool operands_validated = q1_pr.operands_validated;
    const q1_builtin_t *const active_builtins = q1_pr.active_builtins;
    const byte *const active_builtin_sync = q1_pr.active_has_sync ? q1_pr.active_builtin_sync : NULL;
    const int active_numbuiltins = q1_pr.active_numbuiltins;
    const size_t edicts_bytes = (size_t)q1_sv.max_edicts << q1_pr.edict_shift;
    q1_eval_t switch_ref;
    int switch_type = Q1_EV_FLOAT;
    memset(&switch_ref, 0, sizeof(switch_ref));
    q1_eval_t zero_eval;
    q1_eval_t discard_b;
    q1_eval_t discard_c;
    memset(&zero_eval, 0, sizeof(zero_eval));

    while (1) {
        s++;
        if (q_unlikely((uint32_t)s >= (uint32_t)numstatements)) {
            q1_pr.xstatement = s;
            q1_pr.xfunction->profile += local_profile;
            Q1_PR_RunError("statement %d out of range", s);
        }

        const q1_dstatement32_t *st = &statements[s];
        const uint32_t op = st->op;
        q1_eval_t *a, *b, *c;
        if (q_likely(operands_validated)) {
            a = (q1_eval_t *)&globals[(uint32_t)st->a];
            b = (q1_eval_t *)&globals[(uint32_t)st->b];
            c = (q1_eval_t *)&globals[(uint32_t)st->c];
        } else {
            uint32_t wa = 1u, wb = 1u, wc = 1u;
            switch (op) {
            case Q1_OP_ADD_V:
            case Q1_OP_SUB_V:
            case Q1_OP_RANDV2:
                wa = 3u; wb = 3u; wc = 3u; break;
            case Q1_OP_MUL_V:
            case Q1_OP_EQ_V:
            case Q1_OP_NE_V:
            case Q1_OP_STORE_V:
            case Q1_OP_ADDSTORE_V:
            case Q1_OP_SUBSTORE_V:
                wa = 3u; wb = 3u; break;
            case Q1_OP_MUL_FV:
            case Q1_OP_MUL_IV:
                wb = 3u; wc = 3u; break;
            case Q1_OP_MUL_VF:
            case Q1_OP_MUL_VI:
            case Q1_OP_DIV_VF:
            case Q1_OP_RANDV1:
                wa = 3u; wc = 3u; break;
            case Q1_OP_NOT_V:
            case Q1_OP_STOREP_V:
            case Q1_OP_ADDSTOREP_V:
            case Q1_OP_SUBSTOREP_V:
            case Q1_OP_SWITCH_V:
            case Q1_OP_CASE:
                wa = 3u; break;
            case Q1_OP_MULSTORE_VF:
                wb = 3u; break;
            case Q1_OP_LOAD_V:
            case Q1_OP_RANDV0:
                wc = 3u; break;
            default:
                break;
            }
            const uint32_t ng = (uint32_t)numglobals;
            memset(&discard_b, 0, sizeof(discard_b));
            memset(&discard_c, 0, sizeof(discard_c));
            a = ((uint32_t)st->a < ng && ng - (uint32_t)st->a >= wa)
                ? (q1_eval_t *)&globals[(uint32_t)st->a] : &zero_eval;
            b = ((uint32_t)st->b < ng && ng - (uint32_t)st->b >= wb)
                ? (q1_eval_t *)&globals[(uint32_t)st->b] : &discard_b;
            c = ((uint32_t)st->c < ng && ng - (uint32_t)st->c >= wc)
                ? (q1_eval_t *)&globals[(uint32_t)st->c] : &discard_c;
        }

        if (q_unlikely(--runaway <= 0)) {
            q1_pr.xstatement = s;
            q1_pr.xfunction->profile += local_profile;
            Q1_PR_RunError("runaway loop error");
        }

        local_profile++;

        switch (op) {
        case Q1_OP_ADD_F:
            c->_float = a->_float + b->_float;
            break;
        case Q1_OP_ADD_V:
            c->vector[0] = a->vector[0] + b->vector[0];
            c->vector[1] = a->vector[1] + b->vector[1];
            c->vector[2] = a->vector[2] + b->vector[2];
            break;
        case Q1_OP_SUB_F:
            c->_float = a->_float - b->_float;
            break;
        case Q1_OP_SUB_V:
            c->vector[0] = a->vector[0] - b->vector[0];
            c->vector[1] = a->vector[1] - b->vector[1];
            c->vector[2] = a->vector[2] - b->vector[2];
            break;
        case Q1_OP_MUL_F:
            c->_float = a->_float * b->_float;
            break;
        case Q1_OP_MUL_V:
            c->_float = a->vector[0] * b->vector[0] +
                        a->vector[1] * b->vector[1] +
                        a->vector[2] * b->vector[2];
            break;
        case Q1_OP_MUL_FV:
            c->vector[0] = a->_float * b->vector[0];
            c->vector[1] = a->_float * b->vector[1];
            c->vector[2] = a->_float * b->vector[2];
            break;
        case Q1_OP_MUL_VF:
            c->vector[0] = b->_float * a->vector[0];
            c->vector[1] = b->_float * a->vector[1];
            c->vector[2] = b->_float * a->vector[2];
            break;
        case Q1_OP_DIV_F:
            c->_float = (b->_float != 0.0f) ? (a->_float / b->_float) : 0.0f;
            break;

        case Q1_OP_BITAND:
            c->_float = (float)((int32_t)a->_float & (int32_t)b->_float);
            break;
        case Q1_OP_BITOR:
            c->_float = (float)((int32_t)a->_float | (int32_t)b->_float);
            break;

        case Q1_OP_GE:
            c->_float = (a->_float >= b->_float) ? 1.0f : 0.0f;
            break;
        case Q1_OP_LE:
            c->_float = (a->_float <= b->_float) ? 1.0f : 0.0f;
            break;
        case Q1_OP_GT:
            c->_float = (a->_float > b->_float) ? 1.0f : 0.0f;
            break;
        case Q1_OP_LT:
            c->_float = (a->_float < b->_float) ? 1.0f : 0.0f;
            break;

        case Q1_OP_AND:
            c->_float = (a->_float != 0.0f && b->_float != 0.0f) ? 1.0f : 0.0f;
            break;
        case Q1_OP_OR:
            c->_float = (a->_float != 0.0f || b->_float != 0.0f) ? 1.0f : 0.0f;
            break;

        case Q1_OP_NOT_F:
            c->_float = (a->_float == 0.0f) ? 1.0f : 0.0f;
            break;
        case Q1_OP_NOT_V:
            c->_float = (a->vector[0] == 0.0f && a->vector[1] == 0.0f && a->vector[2] == 0.0f) ? 1.0f : 0.0f;
            break;
        case Q1_OP_NOT_S:
            c->_float = (!a->string || !*Q1_PR_GetString(a->string)) ? 1.0f : 0.0f;
            break;
        case Q1_OP_NOT_FNC:
            c->_float = (!a->function) ? 1.0f : 0.0f;
            break;
        case Q1_OP_NOT_ENT:
            c->_float = (Q1_PROG_TO_EDICT(a->edict) == Q1_EDICT_NUM(0)) ? 1.0f : 0.0f;
            break;

        case Q1_OP_EQ_F:
            c->_float = (a->_float == b->_float) ? 1.0f : 0.0f;
            break;
        case Q1_OP_EQ_V:
            c->_float = (a->vector[0] == b->vector[0] &&
                         a->vector[1] == b->vector[1] &&
                         a->vector[2] == b->vector[2]) ? 1.0f : 0.0f;
            break;
        case Q1_OP_EQ_S:
            c->_float = (a->string == b->string ||
                         !strcmp(Q1_PR_GetString(a->string), Q1_PR_GetString(b->string))) ? 1.0f : 0.0f;
            break;
        case Q1_OP_EQ_E:
            c->_float = (a->_int == b->_int) ? 1.0f : 0.0f;
            break;
        case Q1_OP_EQ_FNC:
            c->_float = (a->function == b->function) ? 1.0f : 0.0f;
            break;

        case Q1_OP_NE_F:
            c->_float = (a->_float != b->_float) ? 1.0f : 0.0f;
            break;
        case Q1_OP_NE_V:
            c->_float = (a->vector[0] != b->vector[0] ||
                         a->vector[1] != b->vector[1] ||
                         a->vector[2] != b->vector[2]) ? 1.0f : 0.0f;
            break;
        case Q1_OP_NE_S:
            c->_float = (a->string != b->string &&
                         strcmp(Q1_PR_GetString(a->string), Q1_PR_GetString(b->string)) != 0) ? 1.0f : 0.0f;
            break;
        case Q1_OP_NE_E:
            c->_float = (a->_int != b->_int) ? 1.0f : 0.0f;
            break;
        case Q1_OP_NE_FNC:
            c->_float = (a->function != b->function) ? 1.0f : 0.0f;
            break;

        case Q1_OP_STORE_F:
        case Q1_OP_STORE_ENT:
        case Q1_OP_STORE_FLD:
        case Q1_OP_STORE_S:
        case Q1_OP_STORE_FNC:
            b->_int = a->_int;
            break;
        case Q1_OP_STORE_V:
            b->vector[0] = a->vector[0];
            b->vector[1] = a->vector[1];
            b->vector[2] = a->vector[2];
            break;

        case Q1_OP_STOREP_F:
        case Q1_OP_STOREP_ENT:
        case Q1_OP_STOREP_FLD:
        case Q1_OP_STOREP_S:
        case Q1_OP_STOREP_FNC: {
            if (b->_int < 0 || (size_t)b->_int + 4 > edicts_bytes) {
                Q1_PR_RunError("STOREP out of edict bounds (%d)", b->_int);
            }
            q1_eval_t *ptr = (q1_eval_t *)(q1_sv.edicts + (size_t)b->_int);
            ptr->_int = a->_int;
            break;
        }
        case Q1_OP_STOREP_V: {
            if (b->_int < 0 || (size_t)b->_int + 12 > edicts_bytes) {
                Q1_PR_RunError("STOREP_V out of edict bounds (%d)", b->_int);
            }
            q1_eval_t *ptr = (q1_eval_t *)(q1_sv.edicts + (size_t)b->_int);
            ptr->vector[0] = a->vector[0];
            ptr->vector[1] = a->vector[1];
            ptr->vector[2] = a->vector[2];
            break;
        }

        case Q1_OP_ADDRESS: {
            q1_edict_t *ed = Q1_PROG_TO_EDICT(a->edict);
            if (ed == Q1_EDICT_NUM(0) && q1_sv.state == Q1_SS_ACTIVE) {
                Q1_PR_RunError("assignment to world entity");
            }
            if ((uint32_t)b->_int >= (uint32_t)entityfields) {
                Q1_PR_RunError("field offset %d out of range", b->_int);
            }
            c->_int = (int32_t)(((byte *)&ed->v + (size_t)b->_int * 4) - q1_sv.edicts);
            break;
        }

        case Q1_OP_LOAD_F:
        case Q1_OP_LOAD_FLD:
        case Q1_OP_LOAD_ENT:
        case Q1_OP_LOAD_S:
        case Q1_OP_LOAD_FNC: {
            q1_edict_t *ed = Q1_PROG_TO_EDICT(a->edict);
            if ((uint32_t)b->_int >= (uint32_t)entityfields) {
                Q1_PR_RunError("LOAD field offset %d out of range", b->_int);
            }
            const q1_eval_t *ptr = (const q1_eval_t *)((const float *)&ed->v + b->_int);
            c->_int = ptr->_int;
            break;
        }
        case Q1_OP_LOAD_V: {
            q1_edict_t *ed = Q1_PROG_TO_EDICT(a->edict);
            if (b->_int < 0 || b->_int + 2 >= entityfields) {
                Q1_PR_RunError("LOAD_V field offset %d out of range", b->_int);
            }
            const q1_eval_t *ptr = (const q1_eval_t *)((const float *)&ed->v + b->_int);
            c->vector[0] = ptr->vector[0];
            c->vector[1] = ptr->vector[1];
            c->vector[2] = ptr->vector[2];
            break;
        }

        case Q1_OP_IFNOT:
            if (!a->_int) {
                s += st->b - 1;
            }
            break;
        case Q1_OP_IF:
            if (a->_int) {
                s += st->b - 1;
            }
            break;
        case Q1_OP_GOTO:
            s += st->a - 1;
            break;

        case H2_OP_CALL8H:
        case H2_OP_CALL7H:
        case H2_OP_CALL6H:
        case H2_OP_CALL5H:
        case H2_OP_CALL4H:
        case H2_OP_CALL3H:
        case H2_OP_CALL2H: {
            int32_t *g = (int32_t *)q1_pr.globals;
            uint32_t rc = (uint32_t)st->c;
            if (rc + 2 < (uint32_t)numglobals) {
                g[Q1_OFS_PARM1 + 0] = g[rc + 0];
                g[Q1_OFS_PARM1 + 1] = g[rc + 1];
                g[Q1_OFS_PARM1 + 2] = g[rc + 2];
            } else if (rc < (uint32_t)numglobals) {
                g[Q1_OFS_PARM1 + 0] = g[rc + 0];
                g[Q1_OFS_PARM1 + 1] = 0;
                g[Q1_OFS_PARM1 + 2] = 0;
            }
        }
        /* fallthrough */
        case H2_OP_CALL1H: {
            int32_t *g = (int32_t *)q1_pr.globals;
            uint32_t rb = (uint32_t)st->b;
            if (rb + 2 < (uint32_t)numglobals) {
                g[Q1_OFS_PARM0 + 0] = g[rb + 0];
                g[Q1_OFS_PARM0 + 1] = g[rb + 1];
                g[Q1_OFS_PARM0 + 2] = g[rb + 2];
            } else if (rb < (uint32_t)numglobals) {
                g[Q1_OFS_PARM0 + 0] = g[rb + 0];
                g[Q1_OFS_PARM0 + 1] = 0;
                g[Q1_OFS_PARM0 + 2] = 0;
            }
        }
        /* fallthrough */
        case Q1_OP_CALL0:
        case Q1_OP_CALL1:
        case Q1_OP_CALL2:
        case Q1_OP_CALL3:
        case Q1_OP_CALL4:
        case Q1_OP_CALL5:
        case Q1_OP_CALL6:
        case Q1_OP_CALL7:
        case Q1_OP_CALL8: {
            if (op >= H2_OP_CALL1H && op <= H2_OP_CALL8H) {
                q1_pr.argc = (int)(op - H2_OP_CALL1H + 1);
            } else {
                q1_pr.argc = (int)(op - Q1_OP_CALL0);
            }
            if (!a->function || a->function < 0 || a->function >= numfunctions) {
                Q1_PR_RunError("NULL or invalid function call (%d)", a->function);
            }
            q1_pr.xstatement = s;
            q1_pr.xfunction->profile += local_profile;
            local_profile = 0;
            q1_dfunction_t *newf = &q1_pr.functions[a->function];
            if (newf->first_statement < 0) {
                const int builtin_idx = -newf->first_statement;
                const q1_builtin_t fn =
                    (builtin_idx >= 0 && builtin_idx < active_numbuiltins)
                        ? active_builtins[builtin_idx]
                        : NULL;
                if (q_unlikely(!fn)) {
                    Q1_PR_RunError("Bad builtin call number %d", builtin_idx);
                }
                if (active_builtin_sync && active_builtin_sync[builtin_idx]) {
                    Q1_PR_SyncH2GlobalsOut();
                    fn();
                    Q1_PR_SyncH2GlobalsIn();
                } else {
                    fn();
                }
                break;
            }
            s = Q1_PR_EnterFunction(newf);
            break;
        }

        case Q1_OP_DONE:
        case Q1_OP_RETURN: {
            int32_t *g = (int32_t *)globals;
            uint32_t ra = (uint32_t)st->a;
            if (ra + 2 < (uint32_t)numglobals) {
                g[Q1_OFS_RETURN + 0] = g[ra + 0];
                g[Q1_OFS_RETURN + 1] = g[ra + 1];
                g[Q1_OFS_RETURN + 2] = g[ra + 2];
            } else if (ra < (uint32_t)numglobals) {
                g[Q1_OFS_RETURN + 0] = g[ra + 0];
                g[Q1_OFS_RETURN + 1] = 0;
                g[Q1_OFS_RETURN + 2] = 0;
            }
            q1_pr.xstatement = s;
            q1_pr.xfunction->profile += local_profile;
            local_profile = 0;
            s = Q1_PR_LeaveFunction();
            if (q1_pr.depth == exitdepth) {
                if (q1_pr.is_hexen2 || q1_pr.is_qw) {
                    Q1_PR_SyncH2GlobalsOut();
                }
                return;
            }
            break;
        }

        case Q1_OP_STATE: {
            const bool use_shadow = q1_pr.is_hexen2 || q1_pr.is_qw;
            int32_t self_ofs = use_shadow && q1_pr.h2_g.self >= 0
                                   ? ((int32_t *)q1_pr.globals)[q1_pr.h2_g.self]
                                   : q1_pr.global_struct->self;
            float cur_time = use_shadow && q1_pr.h2_g.time >= 0
                                 ? q1_pr.globals[q1_pr.h2_g.time]
                                 : q1_pr.global_struct->time;
            q1_edict_t *ed = Q1_PROG_TO_EDICT(self_ofs);
            ed->v.nextthink = cur_time + (q1_pr.is_hexen2 ? 0.05f : 0.1f);
            if (a->_float != ed->v.frame) {
                ed->v.frame = a->_float;
            }
            ed->v.think = b->function;
            break;
        }

        case H2_OP_CSTATE:
        case H2_OP_CWSTATE: {
            int32_t self_ofs = q1_pr.is_hexen2 && q1_pr.h2_g.self >= 0
                                   ? ((int32_t *)q1_pr.globals)[q1_pr.h2_g.self]
                                   : q1_pr.global_struct->self;
            float cur_time = q1_pr.is_hexen2 && q1_pr.h2_g.time >= 0
                                 ? q1_pr.globals[q1_pr.h2_g.time]
                                 : q1_pr.global_struct->time;
            q1_edict_t *ed = Q1_PROG_TO_EDICT(self_ofs);
            float first = a->_float;
            float last  = b->_float;
            float lo = (first < last) ? first : last;
            float hi = (first < last) ? last  : first;
            float step = (first > last) ? -1.0f : 1.0f;
            float *frame_ptr = (op == H2_OP_CWSTATE) ? &ed->v.weaponframe : &ed->v.frame;
            float fr = *frame_ptr;
            float wrapped = 0.0f;

            ed->v.nextthink = cur_time + (q1_pr.is_hexen2 ? 0.05f : 0.1f);
            ed->v.think = (q1_func_t)(q1_pr.xfunction - q1_pr.functions);

            if (fr < lo || fr > hi) {
                fr = first;
            } else {
                fr += step;
                if (fr < lo || fr > hi) {
                    wrapped = 1.0f;
                    fr = first;
                }
            }
            *frame_ptr = fr;
            if (q1_pr.is_hexen2 && q1_pr.h2_g.cycle_wrapped >= 0 && q1_pr.h2_g.cycle_wrapped < numglobals) {
                q1_pr.globals[q1_pr.h2_g.cycle_wrapped] = wrapped;
            }
            break;
        }

        case H2_OP_FETCH_GBL_F:
        case H2_OP_FETCH_GBL_S:
        case H2_OP_FETCH_GBL_E:
        case H2_OP_FETCH_GBL_FNC: {
            int idx = (int)b->_float;
            int base = st->a;
            if (base < 1 || base >= numglobals) {
                Q1_PR_RunError("FETCH_GBL base %d out of range", base);
            }
            uint32_t max_idx = (uint32_t)((int32_t *)q1_pr.globals)[base - 1];
            if ((uint32_t)idx > max_idx || base + idx >= numglobals) {
                Q1_PR_RunError("FETCH_GBL index %d out of bounds (max %u)", idx, max_idx);
            }
            c->_int = ((int32_t *)q1_pr.globals)[base + idx];
            break;
        }
        case H2_OP_FETCH_GBL_V: {
            int idx = (int)b->_float;
            int base = st->a;
            if (base < 1 || base >= numglobals) {
                Q1_PR_RunError("FETCH_GBL_V base %d out of range", base);
            }
            uint32_t max_idx = (uint32_t)((int32_t *)q1_pr.globals)[base - 1];
            if ((uint32_t)idx > max_idx || base + idx * 3 + 2 >= numglobals) {
                Q1_PR_RunError("FETCH_GBL_V index %d out of bounds (max %u)", idx, max_idx);
            }
            c->vector[0] = q1_pr.globals[base + idx * 3 + 0];
            c->vector[1] = q1_pr.globals[base + idx * 3 + 1];
            c->vector[2] = q1_pr.globals[base + idx * 3 + 2];
            break;
        }

        /* ----- Extended FTEQCC / Hexen II / PR_EXT_QC_32BIT opcodes ----- */
        case Q1_OP_MULSTORE_F:  b->_float *= a->_float; break;
        case Q1_OP_MULSTORE_VF:
            b->vector[0] *= a->_float;
            b->vector[1] *= a->_float;
            b->vector[2] *= a->_float;
            break;
        case Q1_OP_MULSTOREP_F: {
            if (b->_int < 0 || (size_t)b->_int + 4 > edicts_bytes) Q1_PR_RunError("MULSTOREP_F out of bounds");
            ((q1_eval_t *)(q1_sv.edicts + (size_t)b->_int))->_float *= a->_float;
            break;
        }
        case Q1_OP_MULSTOREP_VF: {
            if (b->_int < 0 || (size_t)b->_int + 12 > edicts_bytes) Q1_PR_RunError("MULSTOREP_VF out of bounds");
            q1_eval_t *p = (q1_eval_t *)(q1_sv.edicts + (size_t)b->_int);
            p->vector[0] *= a->_float; p->vector[1] *= a->_float; p->vector[2] *= a->_float;
            break;
        }
        case Q1_OP_DIVSTORE_F:  b->_float = (a->_float != 0.0f) ? (b->_float / a->_float) : 0.0f; break;
        case Q1_OP_DIVSTOREP_F: {
            if (b->_int < 0 || (size_t)b->_int + 4 > edicts_bytes) Q1_PR_RunError("DIVSTOREP_F out of bounds");
            q1_eval_t *p = (q1_eval_t *)(q1_sv.edicts + (size_t)b->_int);
            p->_float = (a->_float != 0.0f) ? (p->_float / a->_float) : 0.0f;
            break;
        }
        case Q1_OP_ADDSTORE_F:  b->_float += a->_float; break;
        case Q1_OP_ADDSTORE_V:
            b->vector[0] += a->vector[0];
            b->vector[1] += a->vector[1];
            b->vector[2] += a->vector[2];
            break;
        case Q1_OP_ADDSTOREP_F: {
            if (b->_int < 0 || (size_t)b->_int + 4 > edicts_bytes) Q1_PR_RunError("ADDSTOREP_F out of bounds");
            ((q1_eval_t *)(q1_sv.edicts + (size_t)b->_int))->_float += a->_float;
            break;
        }
        case Q1_OP_ADDSTOREP_V: {
            if (b->_int < 0 || (size_t)b->_int + 12 > edicts_bytes) Q1_PR_RunError("ADDSTOREP_V out of bounds");
            q1_eval_t *p = (q1_eval_t *)(q1_sv.edicts + (size_t)b->_int);
            p->vector[0] += a->vector[0]; p->vector[1] += a->vector[1]; p->vector[2] += a->vector[2];
            break;
        }
        case Q1_OP_SUBSTORE_F:  b->_float -= a->_float; break;
        case Q1_OP_SUBSTORE_V:
            b->vector[0] -= a->vector[0];
            b->vector[1] -= a->vector[1];
            b->vector[2] -= a->vector[2];
            break;
        case Q1_OP_SUBSTOREP_F: {
            if (b->_int < 0 || (size_t)b->_int + 4 > edicts_bytes) Q1_PR_RunError("SUBSTOREP_F out of bounds");
            ((q1_eval_t *)(q1_sv.edicts + (size_t)b->_int))->_float -= a->_float;
            break;
        }
        case Q1_OP_SUBSTOREP_V: {
            if (b->_int < 0 || (size_t)b->_int + 12 > edicts_bytes) Q1_PR_RunError("SUBSTOREP_V out of bounds");
            q1_eval_t *p = (q1_eval_t *)(q1_sv.edicts + (size_t)b->_int);
            p->vector[0] -= a->vector[0]; p->vector[1] -= a->vector[1]; p->vector[2] -= a->vector[2];
            break;
        }
        case Q1_OP_THINKTIME: {
            q1_edict_t *ed = Q1_PROG_TO_EDICT(a->edict);
            float cur_time = (q1_pr.is_hexen2 || q1_pr.is_qw) && q1_pr.h2_g.time >= 0
                                 ? q1_pr.globals[q1_pr.h2_g.time]
                                 : q1_pr.global_struct->time;
            ed->v.nextthink = cur_time + b->_float;
            break;
        }
        case Q1_OP_BITSETSTORE_F:  b->_float = (float)((int32_t)b->_float | (int32_t)a->_float); break;
        case Q1_OP_BITSETSTOREP_F: {
            if (b->_int < 0 || (size_t)b->_int + 4 > edicts_bytes) Q1_PR_RunError("BITSETSTOREP_F out of bounds");
            q1_eval_t *p = (q1_eval_t *)(q1_sv.edicts + (size_t)b->_int);
            p->_float = (float)((int32_t)p->_float | (int32_t)a->_float);
            break;
        }
        case Q1_OP_BITCLRSTORE_F:  b->_float = (float)((int32_t)b->_float & ~(int32_t)a->_float); break;
        case Q1_OP_BITCLRSTOREP_F: {
            if (b->_int < 0 || (size_t)b->_int + 4 > edicts_bytes) Q1_PR_RunError("BITCLRSTOREP_F out of bounds");
            q1_eval_t *p = (q1_eval_t *)(q1_sv.edicts + (size_t)b->_int);
            p->_float = (float)((int32_t)p->_float & ~(int32_t)a->_float);
            break;
        }
        case Q1_OP_RAND0: c->_float = (float)(rand() & 0x7fff) / 32768.0f; break;
        case Q1_OP_RAND1: c->_float = ((float)(rand() & 0x7fff) / 32768.0f) * a->_float; break;
        case Q1_OP_RAND2: c->_float = ((float)(rand() & 0x7fff) / 32768.0f) * (b->_float - a->_float) + a->_float; break;
        case Q1_OP_RANDV0:
            c->vector[0] = (float)(rand() & 0x7fff) / 32768.0f;
            c->vector[1] = (float)(rand() & 0x7fff) / 32768.0f;
            c->vector[2] = (float)(rand() & 0x7fff) / 32768.0f;
            break;
        case Q1_OP_RANDV1:
            c->vector[0] = ((float)(rand() & 0x7fff) / 32768.0f) * a->vector[0];
            c->vector[1] = ((float)(rand() & 0x7fff) / 32768.0f) * a->vector[1];
            c->vector[2] = ((float)(rand() & 0x7fff) / 32768.0f) * a->vector[2];
            break;
        case Q1_OP_RANDV2:
            c->vector[0] = ((float)(rand() & 0x7fff) / 32768.0f) * (b->vector[0] - a->vector[0]) + a->vector[0];
            c->vector[1] = ((float)(rand() & 0x7fff) / 32768.0f) * (b->vector[1] - a->vector[1]) + a->vector[1];
            c->vector[2] = ((float)(rand() & 0x7fff) / 32768.0f) * (b->vector[2] - a->vector[2]) + a->vector[2];
            break;

        case Q1_OP_SWITCH_F:   switch_type = Q1_EV_FLOAT;    switch_ref._float   = a->_float;   s += st->b - 1; break;
        case Q1_OP_SWITCH_I:   switch_type = Q1_EV_INTEGER;  switch_ref._int     = a->_int;     s += st->b - 1; break;
        case Q1_OP_SWITCH_S:   switch_type = Q1_EV_STRING;   switch_ref.string   = a->string;   s += st->b - 1; break;
        case Q1_OP_SWITCH_E:   switch_type = Q1_EV_ENTITY;   switch_ref.edict    = a->edict;    s += st->b - 1; break;
        case Q1_OP_SWITCH_FNC: switch_type = Q1_EV_FUNCTION; switch_ref.function = a->function; s += st->b - 1; break;
        case Q1_OP_SWITCH_V:
            switch_type = Q1_EV_VECTOR;
            VectorCopy(a->vector, switch_ref.vector);
            s += st->b - 1;
            break;
        case Q1_OP_CASE: {
            bool match = false;
            switch (switch_type) {
            case Q1_EV_FLOAT:    match = (a->_float == switch_ref._float); break;
            case Q1_EV_INTEGER:  match = (a->_int == switch_ref._int); break;
            case Q1_EV_ENTITY:   match = (a->edict == switch_ref.edict); break;
            case Q1_EV_FUNCTION: match = (a->function == switch_ref.function); break;
            case Q1_EV_STRING:   match = !strcmp(Q1_PR_GetString(a->string), Q1_PR_GetString(switch_ref.string)); break;
            case Q1_EV_VECTOR:   match = (a->vector[0] == switch_ref.vector[0] && a->vector[1] == switch_ref.vector[1] && a->vector[2] == switch_ref.vector[2]); break;
            }
            if (match) s += st->b - 1;
            break;
        }
        case Q1_OP_CASERANGE: {
            bool match = (switch_type == Q1_EV_INTEGER)
                             ? (switch_ref._int >= a->_int && switch_ref._int <= b->_int)
                             : (switch_ref._float >= a->_float && switch_ref._float <= b->_float);
            if (match) s += st->c - 1;
            break;
        }

        case Q1_OP_STORE_I:     b->_int = a->_int; break;
        case Q1_OP_STORE_IF:    b->_float = (float)a->_int; break;
        case Q1_OP_STORE_FI:    b->_int = (int32_t)a->_float; break;
        case Q1_OP_CONV_ITOF:   c->_float = (float)a->_int; break;
        case Q1_OP_CONV_FTOI:   c->_int = (int32_t)a->_float; break;
        case Q1_OP_LOAD_I: {
            q1_edict_t *ed = Q1_PROG_TO_EDICT(a->edict);
            if (b->_int < 0 || b->_int >= q1_pr.progs->entityfields) Q1_PR_RunError("LOAD_I field %d out of range", b->_int);
            c->_int = ((const q1_eval_t *)((const float *)&ed->v + b->_int))->_int;
            break;
        }
        case Q1_OP_STOREP_I: {
            if (b->_int < 0 || (size_t)b->_int + 4 > edicts_bytes) Q1_PR_RunError("STOREP_I out of bounds");
            ((q1_eval_t *)(q1_sv.edicts + (size_t)b->_int))->_int = a->_int;
            break;
        }
        case Q1_OP_STOREP_IF: {
            if (b->_int < 0 || (size_t)b->_int + 4 > edicts_bytes) Q1_PR_RunError("STOREP_IF out of bounds");
            ((q1_eval_t *)(q1_sv.edicts + (size_t)b->_int))->_float = (float)a->_int;
            break;
        }
        case Q1_OP_STOREP_FI: {
            if (b->_int < 0 || (size_t)b->_int + 4 > edicts_bytes) Q1_PR_RunError("STOREP_FI out of bounds");
            ((q1_eval_t *)(q1_sv.edicts + (size_t)b->_int))->_int = (int32_t)a->_float;
            break;
        }
        case Q1_OP_ADD_I:       c->_int = a->_int + b->_int; break;
        case Q1_OP_ADD_FI:      c->_float = a->_float + (float)b->_int; break;
        case Q1_OP_ADD_IF:      c->_float = (float)a->_int + b->_float; break;
        case Q1_OP_SUB_I:       c->_int = a->_int - b->_int; break;
        case Q1_OP_SUB_FI:      c->_float = a->_float - (float)b->_int; break;
        case Q1_OP_SUB_IF:      c->_float = (float)a->_int - b->_float; break;
        case Q1_OP_MUL_I:       c->_int = a->_int * b->_int; break;
        case Q1_OP_MUL_IF:      c->_float = (float)a->_int * b->_float; break;
        case Q1_OP_MUL_FI:      c->_float = a->_float * (float)b->_int; break;
        case Q1_OP_MUL_VI:
            c->vector[0] = a->vector[0] * (float)b->_int;
            c->vector[1] = a->vector[1] * (float)b->_int;
            c->vector[2] = a->vector[2] * (float)b->_int;
            break;
        case Q1_OP_MUL_IV:
            c->vector[0] = (float)a->_int * b->vector[0];
            c->vector[1] = (float)a->_int * b->vector[1];
            c->vector[2] = (float)a->_int * b->vector[2];
            break;
        case Q1_OP_DIV_I:
            if (b->_int == 0) {
                c->_int = 0;
            } else if (a->_int == INT32_MIN && b->_int == -1) {
                c->_int = INT32_MIN;
            } else {
                c->_int = a->_int / b->_int;
            }
            break;
        case Q1_OP_DIV_U:       c->_int = ((uint32_t)b->_int != 0u) ? (int32_t)((uint32_t)a->_int / (uint32_t)b->_int) : 0; break;
        case Q1_OP_DIV_IF:      c->_float = (b->_float != 0.0f) ? ((float)a->_int / b->_float) : 0.0f; break;
        case Q1_OP_DIV_FI:      c->_float = (b->_int != 0) ? (a->_float / (float)b->_int) : 0.0f; break;
        case Q1_OP_DIV_VF: {
            float inv = (b->_float != 0.0f) ? (1.0f / b->_float) : 0.0f;
            c->vector[0] = a->vector[0] * inv;
            c->vector[1] = a->vector[1] * inv;
            c->vector[2] = a->vector[2] * inv;
            break;
        }
        case Q1_OP_BITAND_I:    c->_int = a->_int & b->_int; break;
        case Q1_OP_BITOR_I:     c->_int = a->_int | b->_int; break;
        case Q1_OP_BITXOR_I:    c->_int = a->_int ^ b->_int; break;
        case Q1_OP_LSHIFT_I:    c->_int = (b->_int >= 0 && b->_int < 32) ? (int32_t)((uint32_t)a->_int << b->_int) : 0; break;
        case Q1_OP_RSHIFT_I:    c->_int = (b->_int >= 0 && b->_int < 32) ? (a->_int >> b->_int) : 0; break;
        case Q1_OP_RSHIFT_U:    c->_int = (b->_int >= 0 && b->_int < 32) ? (int32_t)((uint32_t)a->_int >> b->_int) : 0; break;
        case Q1_OP_BITAND_IF:   c->_int = a->_int & (int32_t)b->_float; break;
        case Q1_OP_BITOR_IF:    c->_int = a->_int | (int32_t)b->_float; break;
        case Q1_OP_BITAND_FI:   c->_int = (int32_t)a->_float & b->_int; break;
        case Q1_OP_BITOR_FI:    c->_int = (int32_t)a->_float | b->_int; break;
        case Q1_OP_EQ_I:        c->_int = (a->_int == b->_int) ? 1 : 0; break;
        case Q1_OP_NE_I:        c->_int = (a->_int != b->_int) ? 1 : 0; break;
        case Q1_OP_LE_I:        c->_int = (a->_int <= b->_int) ? 1 : 0; break;
        case Q1_OP_GE_I:        c->_int = (a->_int >= b->_int) ? 1 : 0; break;
        case Q1_OP_LT_I:        c->_int = (a->_int <  b->_int) ? 1 : 0; break;
        case Q1_OP_GT_I:        c->_int = (a->_int >  b->_int) ? 1 : 0; break;
        case Q1_OP_LE_U:        c->_int = ((uint32_t)a->_int <= (uint32_t)b->_int) ? 1 : 0; break;
        case Q1_OP_LT_U:        c->_int = ((uint32_t)a->_int <  (uint32_t)b->_int) ? 1 : 0; break;
        case Q1_OP_EQ_IF:       c->_int = ((float)a->_int == b->_float) ? 1 : 0; break;
        case Q1_OP_EQ_FI:       c->_int = (a->_float == (float)b->_int) ? 1 : 0; break;
        case Q1_OP_NE_IF:       c->_int = ((float)a->_int != b->_float) ? 1 : 0; break;
        case Q1_OP_NE_FI:       c->_int = (a->_float != (float)b->_int) ? 1 : 0; break;
        case Q1_OP_LE_IF:       c->_int = ((float)a->_int <= b->_float) ? 1 : 0; break;
        case Q1_OP_GE_IF:       c->_int = ((float)a->_int >= b->_float) ? 1 : 0; break;
        case Q1_OP_LT_IF:       c->_int = ((float)a->_int <  b->_float) ? 1 : 0; break;
        case Q1_OP_GT_IF:       c->_int = ((float)a->_int >  b->_float) ? 1 : 0; break;
        case Q1_OP_LE_FI:       c->_int = (a->_float <= (float)b->_int) ? 1 : 0; break;
        case Q1_OP_GE_FI:       c->_int = (a->_float >= (float)b->_int) ? 1 : 0; break;
        case Q1_OP_LT_FI:       c->_int = (a->_float <  (float)b->_int) ? 1 : 0; break;
        case Q1_OP_GT_FI:       c->_int = (a->_float >  (float)b->_int) ? 1 : 0; break;
        case Q1_OP_AND_I:       c->_int = (a->_int && b->_int) ? 1 : 0; break;
        case Q1_OP_OR_I:        c->_int = (a->_int || b->_int) ? 1 : 0; break;
        case Q1_OP_AND_IF:      c->_int = (a->_int && b->_float != 0.0f) ? 1 : 0; break;
        case Q1_OP_OR_IF:       c->_int = (a->_int || b->_float != 0.0f) ? 1 : 0; break;
        case Q1_OP_AND_FI:      c->_int = (a->_float != 0.0f && b->_int) ? 1 : 0; break;
        case Q1_OP_OR_FI:       c->_int = (a->_float != 0.0f || b->_int) ? 1 : 0; break;
        case Q1_OP_NOT_I:       c->_int = (!a->_int) ? 1 : 0; break;
        case Q1_OP_IF_S:        if (*Q1_PR_GetString(a->string))  s += st->b - 1; break;
        case Q1_OP_IFNOT_S:     if (!*Q1_PR_GetString(a->string)) s += st->b - 1; break;
        case Q1_OP_IF_F:        if (a->_float != 0.0f) s += st->b - 1; break;
        case Q1_OP_IFNOT_F:     if (a->_float == 0.0f) s += st->b - 1; break;
        case Q1_OP_BOUNDCHECK:
            if ((uint32_t)a->_int < (uint32_t)st->c || (uint32_t)a->_int >= (uint32_t)st->b) {
                Q1_PR_RunError("array index %d out of bounds [%d..%d)", a->_int, st->c, st->b);
            }
            break;

        default:
            Q1_PR_RunError("Bad opcode %u", op);
        }
    }
}
