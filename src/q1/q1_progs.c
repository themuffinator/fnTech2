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
#include "q1/q1_server.h"
#include "common/common.h"
#include "common/crc.h"
#include "common/files.h"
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
 *   num < 0                        : ~num = index into known_strings[]
 * ========================================================================= */

const char *Q1_PR_GetString(q1_string_t num)
{
    if (num >= 0 && num < q1_pr.strings_size && q1_pr.strings) {
        return q1_pr.strings + num;
    }
    if (num < 0) {
        int idx = -1 - num;
        if (idx >= 0 && idx < q1_pr.num_known_strings && q1_pr.known_strings[idx]) {
            return q1_pr.known_strings[idx];
        }
    }
    return "";
}

static q1_string_t Q1_PR_AddKnownString(char *owned)
{
    if (q1_pr.num_known_strings >= q1_pr.max_known_strings) {
        int new_max = q1_pr.max_known_strings ? q1_pr.max_known_strings * 2 : 1024;
        q1_pr.known_strings = Z_Realloc(q1_pr.known_strings, sizeof(char *) * (size_t)new_max);
        q1_pr.max_known_strings = new_max;
    }
    int idx = q1_pr.num_known_strings++;
    q1_pr.known_strings[idx] = owned;
    return -1 - idx;
}

q1_string_t Q1_PR_SetEngineString(const char *s)
{
    if (!s || !s[0]) {
        return 0;
    }
    if (q1_pr.strings && s >= q1_pr.strings && s < q1_pr.strings + q1_pr.strings_size) {
        return (q1_string_t)(s - q1_pr.strings);
    }
    for (int i = 0; i < q1_pr.num_known_strings; i++) {
        if (q1_pr.known_strings[i] && !strcmp(q1_pr.known_strings[i], s)) {
            return -1 - i;
        }
    }
    return Q1_PR_AddKnownString(Z_CopyString(s));
}

q1_string_t Q1_PR_AllocString(int buffer_length, char **out_ptr)
{
    if (buffer_length < 1) buffer_length = 1;
    char *mem = Z_Mallocz((size_t)buffer_length);
    if (out_ptr) {
        *out_ptr = mem;
    }
    return Q1_PR_AddKnownString(mem);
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
    return Q1_PR_AddKnownString(dst);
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
    int n = (int)(diff / q1_pr.edict_size);
    if (n < 0 || n >= q1_sv.max_edicts) {
        Com_Error(ERR_DROP, "Q1_NUM_FOR_EDICT: bad pointer");
    }
    return n;
}

q1_edict_t *Q1_PROG_TO_EDICT(int32_t e)
{
    if (!q1_sv.edicts || q1_pr.edict_size <= 0) {
        Com_Error(ERR_DROP, "Q1_PROG_TO_EDICT: no edicts allocated");
    }
    if (e < 0 || (size_t)e >= (size_t)q1_sv.max_edicts * (size_t)q1_pr.edict_size ||
        (e % q1_pr.edict_size) != 0) {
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

q1_edict_t *Q1_ED_Alloc(void)
{
    int i;
    q1_edict_t *e;

    for (i = q1_svs.maxclients + 1; i < q1_sv.num_edicts; i++) {
        e = Q1_EDICT_NUM(i);
        // Retail Q1 rule: wait 2 seconds before reusing a freed edict slot
        if (e->free && (e->freetime < 2.0f || q1_sv.time - e->freetime > 0.5)) {
            Q1_ED_ClearEdict(e);
            return e;
        }
    }

    if (i >= q1_sv.max_edicts) {
        // Fallback: reuse any free slot even if recently freed
        for (i = q1_svs.maxclients + 1; i < q1_sv.num_edicts; i++) {
            e = Q1_EDICT_NUM(i);
            if (e->free) {
                Q1_ED_ClearEdict(e);
                return e;
            }
        }
        Com_Error(ERR_DROP, "Q1_ED_Alloc: no free edicts (max %d)", q1_sv.max_edicts);
    }

    q1_sv.num_edicts++;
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

q1_ddef_t *Q1_ED_FindField(const char *name)
{
    if (!q1_pr.progs || !name) return NULL;
    for (int i = 0; i < q1_pr.progs->numfielddefs; i++) {
        q1_ddef_t *d = &q1_pr.fielddefs[i];
        if (!strcmp(Q1_PR_GetString(d->s_name), name)) {
            return d;
        }
    }
    return NULL;
}

q1_ddef_t *Q1_ED_FindGlobal(const char *name)
{
    if (!q1_pr.progs || !name) return NULL;
    for (int i = 0; i < q1_pr.progs->numglobaldefs; i++) {
        q1_ddef_t *d = &q1_pr.globaldefs[i];
        if (!strcmp(Q1_PR_GetString(d->s_name), name)) {
            return d;
        }
    }
    return NULL;
}

q1_dfunction_t *Q1_ED_FindFunction(const char *name)
{
    if (!q1_pr.progs || !name) return NULL;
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
    if (q1_pr.known_strings) {
        for (int i = 0; i < q1_pr.num_known_strings; i++) {
            Z_Freep(&q1_pr.known_strings[i]);
        }
        Z_Freep(&q1_pr.known_strings);
    }
    Z_Freep(&q1_pr.progs);
    memset(&q1_pr, 0, sizeof(q1_pr));
    q1_pr.ofs_alpha = -1;
    q1_pr.ofs_scale = -1;
    q1_pr.ofs_items2 = -1;
}

static bool Q1_CheckSection(int32_t ofs, int32_t count, size_t elem_size, size_t total_len)
{
    if (ofs < 0 || count < 0) return false;
    uint64_t bytes = (uint64_t)count * (uint64_t)elem_size;
    return (uint64_t)ofs + bytes <= (uint64_t)total_len;
}

bool Q1_PR_LoadProgsFromMemory(const byte *raw, size_t len)
{
    Q1_PR_Shutdown();

    if (!raw || len < sizeof(q1_dprograms_t)) {
        Com_EPrintf("Q1_PR_LoadProgs: file too small\n");
        return false;
    }

    // Compute Q1 16-bit CRC (used by retail savegames / diagnostics)
    uint16_t crc = 0xffff;
    for (size_t i = 0; i < len; i++) {
        // Standard CCITT/Quake CRC step
        crc = CRC_Block(raw, len);
        break;
    }

    byte *copy = Z_Malloc(len + 1);
    memcpy(copy, raw, len);
    copy[len] = '\0';

    q1_dprograms_t *hdr = (q1_dprograms_t *)copy;
    // Byte-swap header fields for portability
    int32_t *hdr_ints = (int32_t *)hdr;
    for (size_t i = 0; i < sizeof(q1_dprograms_t) / 4; i++) {
        hdr_ints[i] = (int32_t)LittleLong((uint32_t)hdr_ints[i]);
    }

    if (hdr->version != Q1_PROG_VERSION) {
        Com_EPrintf("Q1_PR_LoadProgs: unsupported progs.dat version %d (expected %d)\n",
                    hdr->version, Q1_PROG_VERSION);
        Z_Free(copy);
        return false;
    }

    if (hdr->crc != Q1_PROGHEADER_CRC) {
        Com_WPrintf("Q1_PR_LoadProgs: progs.dat header CRC %d differs from standard %d (continuing)\n",
                    hdr->crc, Q1_PROGHEADER_CRC);
    }

    if (!Q1_CheckSection(hdr->ofs_statements, hdr->numstatements, sizeof(q1_dstatement_t), len) ||
        !Q1_CheckSection(hdr->ofs_globaldefs, hdr->numglobaldefs, sizeof(q1_ddef_t), len) ||
        !Q1_CheckSection(hdr->ofs_fielddefs,  hdr->numfielddefs,  sizeof(q1_ddef_t), len) ||
        !Q1_CheckSection(hdr->ofs_functions,  hdr->numfunctions,  sizeof(q1_dfunction_t), len) ||
        !Q1_CheckSection(hdr->ofs_strings,    hdr->numstrings,    1, len) ||
        !Q1_CheckSection(hdr->ofs_globals,    hdr->numglobals,    4, len)) {
        Com_EPrintf("Q1_PR_LoadProgs: section bounds out of range\n");
        Z_Free(copy);
        return false;
    }

    if (hdr->numglobals < (int32_t)(sizeof(q1_globalvars_t) / 4) ||
        hdr->entityfields < (int32_t)(sizeof(q1_entvars_t) / 4) ||
        hdr->entityfields > 8192 ||
        hdr->numfunctions < 1 || hdr->numstatements < 1) {
        Com_EPrintf("Q1_PR_LoadProgs: invalid global/entity field counts\n");
        Z_Free(copy);
        return false;
    }

    q1_pr.progs = hdr;
    q1_pr.crc = crc;
    q1_pr.functions = (q1_dfunction_t *)(copy + hdr->ofs_functions);
    q1_pr.strings = (char *)(copy + hdr->ofs_strings);
    q1_pr.strings_size = hdr->numstrings;
    q1_pr.globaldefs = (q1_ddef_t *)(copy + hdr->ofs_globaldefs);
    q1_pr.fielddefs = (q1_ddef_t *)(copy + hdr->ofs_fielddefs);
    q1_pr.statements = (q1_dstatement_t *)(copy + hdr->ofs_statements);
    q1_pr.global_struct = (q1_globalvars_t *)(copy + hdr->ofs_globals);
    q1_pr.globals = (float *)q1_pr.global_struct;

    // Ensure strings lump is NUL-terminated at end
    if (q1_pr.strings_size > 0) {
        q1_pr.strings[q1_pr.strings_size - 1] = '\0';
    }

    // Align edict size to 8 bytes
    size_t raw_ed_sz = offsetof(q1_edict_t, v) + (size_t)hdr->entityfields * 4;
    q1_pr.edict_size = (int)((raw_ed_sz + 7) & ~((size_t)7));

#if USE_BIG_ENDIAN
    for (int i = 0; i < hdr->numstatements; i++) {
        q1_pr.statements[i].op = LittleShort(q1_pr.statements[i].op);
        q1_pr.statements[i].a  = (int16_t)LittleShort((uint16_t)q1_pr.statements[i].a);
        q1_pr.statements[i].b  = (int16_t)LittleShort((uint16_t)q1_pr.statements[i].b);
        q1_pr.statements[i].c  = (int16_t)LittleShort((uint16_t)q1_pr.statements[i].c);
    }
    for (int i = 0; i < hdr->numfunctions; i++) {
        q1_pr.functions[i].first_statement = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].first_statement);
        q1_pr.functions[i].parm_start      = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].parm_start);
        q1_pr.functions[i].s_name          = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].s_name);
        q1_pr.functions[i].s_file          = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].s_file);
        q1_pr.functions[i].numparms        = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].numparms);
        q1_pr.functions[i].locals          = (int32_t)LittleLong((uint32_t)q1_pr.functions[i].locals);
    }
    for (int i = 0; i < hdr->numglobaldefs; i++) {
        q1_pr.globaldefs[i].type   = LittleShort(q1_pr.globaldefs[i].type);
        q1_pr.globaldefs[i].ofs    = LittleShort(q1_pr.globaldefs[i].ofs);
        q1_pr.globaldefs[i].s_name = (int32_t)LittleLong((uint32_t)q1_pr.globaldefs[i].s_name);
    }
    for (int i = 0; i < hdr->numfielddefs; i++) {
        q1_pr.fielddefs[i].type   = LittleShort(q1_pr.fielddefs[i].type);
        q1_pr.fielddefs[i].ofs    = LittleShort(q1_pr.fielddefs[i].ofs);
        q1_pr.fielddefs[i].s_name = (int32_t)LittleLong((uint32_t)q1_pr.fielddefs[i].s_name);
    }
    for (int i = 0; i < hdr->numglobals; i++) {
        ((int32_t *)q1_pr.globals)[i] = (int32_t)LittleLong(((uint32_t *)q1_pr.globals)[i]);
    }
#endif

    // Probe optional mod fields (alpha, scale, items2)
    q1_ddef_t *f_alpha  = Q1_ED_FindField("alpha");
    q1_ddef_t *f_scale  = Q1_ED_FindField("scale");
    q1_ddef_t *f_items2 = Q1_ED_FindField("items2");
    q1_pr.ofs_alpha  = f_alpha  ? (int)f_alpha->ofs  : -1;
    q1_pr.ofs_scale  = f_scale  ? (int)f_scale->ofs  : -1;
    q1_pr.ofs_items2 = f_items2 ? (int)f_items2->ofs : -1;

    Com_DPrintf("Q1_PR_LoadProgs: loaded %d statements, %d functions, %d globals, %d entityfields (edict=%d B)\n",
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

bool Q1_ED_ParseEpair(void *base, const q1_ddef_t *key, const char *s)
{
    if (!base || !key || !s) return false;
    q1_eval_t *d = (q1_eval_t *)((int32_t *)base + key->ofs);
    const int type = key->type & ~Q1_DEF_SAVEGLOBAL;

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
        q1_ddef_t *def = Q1_ED_FindField(s);
        if (!def) {
            Com_DPrintf("Q1_ED_ParseEpair: can't find field %s\n", s);
            return false;
        }
        d->_int = def->ofs;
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

        q1_ddef_t *key = Q1_ED_FindField(keyname);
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
            return data;
        }
        Q_strlcpy(keyname, token, sizeof(keyname));

        data = Q1_ParseToken(data, token, sizeof(token));
        if (!data || token[0] == '}') {
            Com_Error(ERR_DROP, "Q1_ED_ParseGlobals: unexpected EOF or brace");
        }

        q1_ddef_t *key = Q1_ED_FindGlobal(keyname);
        if (!key) {
            Com_DPrintf("Q1_ED_ParseGlobals: '%s' is not a global\n", keyname);
            continue;
        }
        Q1_ED_ParseEpair(q1_pr.globals, key, token);
    }
}

void Q1_ED_LoadFromFile(const char *data)
{
    char token[1024];
    q1_edict_t *ent = NULL;
    int inhibit = 0;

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
                int sk = q1_skill ? q1_skill->integer : 1;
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

        q1_dfunction_t *func = Q1_ED_FindFunction(classname);
        if (!func) {
            Com_DPrintf("No spawn function for '%s'\n", classname);
            Q1_ED_Free(ent);
            continue;
        }

        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);
        Q1_PR_ExecuteProgram((q1_func_t)(func - q1_pr.functions));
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
        Q_snprintf(buf, sz, "%g", val->_float);
        break;
    case Q1_EV_VECTOR:
        Q_snprintf(buf, sz, "%g %g %g", val->vector[0], val->vector[1], val->vector[2]);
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
    FS_FPrintf(f, "{\n");
    for (int i = 0; i < q1_pr.progs->numglobaldefs; i++) {
        q1_ddef_t *def = &q1_pr.globaldefs[i];
        int type = def->type;
        if (!(type & Q1_DEF_SAVEGLOBAL)) continue;
        type &= ~Q1_DEF_SAVEGLOBAL;
        if (type != Q1_EV_STRING && type != Q1_EV_FLOAT && type != Q1_EV_ENTITY) continue;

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
            q1_ddef_t *d = &q1_pr.fielddefs[i];
            const char *name = Q1_PR_GetString(d->s_name);
            size_t nlen = strlen(name);
            if (nlen >= 2 && name[nlen - 2] == '_') {
                continue; // skip vector _x/_y/_z aliases
            }
            const int32_t *v = (const int32_t *)&ed->v + d->ofs;
            int type = d->type & ~Q1_DEF_SAVEGLOBAL;
            int count = (type == Q1_EV_VECTOR) ? 3 : 1;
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
        q1_ddef_t *d = &q1_pr.fielddefs[i];
        const char *name = Q1_PR_GetString(d->s_name);
        size_t nlen = strlen(name);
        if (nlen >= 2 && name[nlen - 2] == '_') continue;
        const int32_t *v = (const int32_t *)&ed->v + d->ofs;
        int type = d->type & ~Q1_DEF_SAVEGLOBAL;
        int count = (type == Q1_EV_VECTOR) ? 3 : 1;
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

    for (int i = 0; i < c; i++) {
        q1_pr.localstack[q1_pr.localstack_used + i] = ((int32_t *)q1_pr.globals)[f->parm_start + i];
    }
    q1_pr.localstack_used += c;

    int o = f->parm_start;
    for (int i = 0; i < f->numparms && i < Q1_MAX_PARMS; i++) {
        for (int j = 0; j < f->parm_size[i]; j++) {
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
    for (int i = 0; i < c; i++) {
        ((int32_t *)q1_pr.globals)[q1_pr.xfunction->parm_start + i] =
            q1_pr.localstack[q1_pr.localstack_used + i];
    }

    q1_pr.depth--;
    q1_pr.xfunction = q1_pr.stack[q1_pr.depth].f;
    return q1_pr.stack[q1_pr.depth].s;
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

    q1_dfunction_t *f = &q1_pr.functions[fnum];
    int runaway = Q1_PR_RUNAWAY_LIMIT;
    int exitdepth = q1_pr.depth;
    int s = Q1_PR_EnterFunction(f);

    const int numglobals = q1_pr.progs->numglobals;
    const int numstatements = q1_pr.progs->numstatements;
    const size_t edicts_bytes = (size_t)q1_sv.max_edicts * (size_t)q1_pr.edict_size;

    while (1) {
        s++;
        if (s < 0 || s >= numstatements) {
            Q1_PR_RunError("statement %d out of range", s);
        }

        const q1_dstatement_t *st = &q1_pr.statements[s];
        const uint16_t op = st->op;
        q1_eval_t *a = (q1_eval_t *)&q1_pr.globals[(uint16_t)st->a];
        q1_eval_t *b = (q1_eval_t *)&q1_pr.globals[(uint16_t)st->b];
        q1_eval_t *c = (q1_eval_t *)&q1_pr.globals[(uint16_t)st->c];

        if (--runaway <= 0) {
            Q1_PR_RunError("runaway loop error");
        }

        q1_pr.xfunction->profile++;
        q1_pr.xstatement = s;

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
            c->_float = (!strcmp(Q1_PR_GetString(a->string), Q1_PR_GetString(b->string))) ? 1.0f : 0.0f;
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
            c->_float = (strcmp(Q1_PR_GetString(a->string), Q1_PR_GetString(b->string)) != 0) ? 1.0f : 0.0f;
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
            if (b->_int < 0 || b->_int >= q1_pr.progs->entityfields) {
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
            if (b->_int < 0 || b->_int >= q1_pr.progs->entityfields) {
                Q1_PR_RunError("LOAD field offset %d out of range", b->_int);
            }
            const q1_eval_t *ptr = (const q1_eval_t *)((const float *)&ed->v + b->_int);
            c->_int = ptr->_int;
            break;
        }
        case Q1_OP_LOAD_V: {
            q1_edict_t *ed = Q1_PROG_TO_EDICT(a->edict);
            if (b->_int < 0 || b->_int + 2 >= q1_pr.progs->entityfields) {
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

        case Q1_OP_CALL0:
        case Q1_OP_CALL1:
        case Q1_OP_CALL2:
        case Q1_OP_CALL3:
        case Q1_OP_CALL4:
        case Q1_OP_CALL5:
        case Q1_OP_CALL6:
        case Q1_OP_CALL7:
        case Q1_OP_CALL8: {
            q1_pr.argc = (int)(op - Q1_OP_CALL0);
            if (!a->function || a->function < 0 || a->function >= q1_pr.progs->numfunctions) {
                Q1_PR_RunError("NULL or invalid function call (%d)", a->function);
            }
            q1_dfunction_t *newf = &q1_pr.functions[a->function];
            if (newf->first_statement < 0) {
                int builtin_idx = -newf->first_statement;
                if (builtin_idx >= q1_pr_numbuiltins || !q1_pr_builtins[builtin_idx]) {
                    Q1_PR_RunError("Bad builtin call number %d", builtin_idx);
                }
                q1_pr_builtins[builtin_idx]();
                break;
            }
            s = Q1_PR_EnterFunction(newf);
            break;
        }

        case Q1_OP_DONE:
        case Q1_OP_RETURN: {
            int32_t *g = (int32_t *)q1_pr.globals;
            if ((uint16_t)st->a + 2 < (uint32_t)numglobals) {
                g[Q1_OFS_RETURN + 0] = g[(uint16_t)st->a + 0];
                g[Q1_OFS_RETURN + 1] = g[(uint16_t)st->a + 1];
                g[Q1_OFS_RETURN + 2] = g[(uint16_t)st->a + 2];
            } else {
                g[Q1_OFS_RETURN + 0] = g[(uint16_t)st->a + 0];
                g[Q1_OFS_RETURN + 1] = 0;
                g[Q1_OFS_RETURN + 2] = 0;
            }
            s = Q1_PR_LeaveFunction();
            if (q1_pr.depth == exitdepth) {
                return;
            }
            break;
        }

        case Q1_OP_STATE: {
            q1_edict_t *ed = Q1_PROG_TO_EDICT(q1_pr.global_struct->self);
            ed->v.nextthink = q1_pr.global_struct->time + 0.1f;
            if (a->_float != ed->v.frame) {
                ed->v.frame = a->_float;
            }
            ed->v.think = b->function;
            break;
        }

        default:
            Q1_PR_RunError("Bad opcode %u", op);
        }
    }
}
