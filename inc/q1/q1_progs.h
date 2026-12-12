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

#pragma once

#include "q1/q1_defs.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef union {
    q1_string_t     string;
    float           _float;
    float           vector[3];
    q1_func_t       function;
    int32_t         _int;
    int32_t         edict;
} q1_eval_t;

typedef void (*q1_builtin_t)(void);

#define Q1_MAX_STACK_DEPTH  64
#define Q1_LOCALSTACK_SIZE  4096

typedef struct {
    int             s;
    q1_dfunction_t  *f;
} q1_prstack_t;

typedef struct {
    q1_dprograms_t  *progs;
    q1_dfunction_t  *functions;
    char            *strings;
    int             strings_size;
    q1_ddef_t       *globaldefs;
    q1_ddef_t       *fielddefs;
    q1_dstatement_t *statements;
    q1_globalvars_t *global_struct;
    float           *globals;

    int             edict_size;     // bytes per q1_edict_t slot
    uint16_t        crc;

    /* Known dynamic/engine strings table (64-bit safe negative string_t indices) */
    char            **known_strings;
    int             num_known_strings;
    int             max_known_strings;

    /* Optional mod field offsets (-1 if absent in progs.dat) */
    int             ofs_alpha;
    int             ofs_scale;
    int             ofs_items2;     // Hipnotic/Rogue secondary items global/field

    /* VM execution state */
    q1_prstack_t    stack[Q1_MAX_STACK_DEPTH];
    int             depth;
    int32_t         localstack[Q1_LOCALSTACK_SIZE];
    int             localstack_used;
    bool            trace;
    q1_dfunction_t  *xfunction;
    int             xstatement;
    int             argc;

    /* Scratch ring buffer for temporary string returns (ftos/vtos) */
    char            temp_strings[16][128];
    int             temp_string_idx;
} q1_pr_state_t;

extern q1_pr_state_t q1_pr;

/* Lifecycle */
bool Q1_PR_LoadProgsFromMemory(const byte *raw, size_t len);
bool Q1_PR_LoadProgs(const char *filename);
void Q1_PR_Shutdown(void);

/* 64-bit-safe string handles */
const char *Q1_PR_GetString(q1_string_t num);
q1_string_t Q1_PR_SetEngineString(const char *s);
q1_string_t Q1_PR_AllocString(int buffer_length, char **out_ptr);
q1_string_t Q1_PR_NewString(const char *src);

/* Edict conversion helpers (QuakeC uses byte offsets from edicts base) */
q1_edict_t *Q1_EDICT_NUM(int n);
int         Q1_NUM_FOR_EDICT(const q1_edict_t *e);
q1_edict_t *Q1_PROG_TO_EDICT(int32_t e);
int32_t     Q1_EDICT_TO_PROG(const q1_edict_t *e);

/* Edict & field lookup */
q1_edict_t *Q1_ED_Alloc(void);
void        Q1_ED_Free(q1_edict_t *ed);
void        Q1_ED_ClearEdict(q1_edict_t *e);
q1_ddef_t  *Q1_ED_FindField(const char *name);
q1_ddef_t  *Q1_ED_FindGlobal(const char *name);
q1_dfunction_t *Q1_ED_FindFunction(const char *name);
q1_eval_t  *Q1_GetEdictFieldValue(q1_edict_t *ed, int field_ofs);
bool        Q1_ED_ParseEpair(void *base, const q1_ddef_t *key, const char *s);
const char *Q1_ED_ParseEdict(const char *data, q1_edict_t *ent);
const char *Q1_ED_ParseGlobals(const char *data);
void        Q1_ED_LoadFromFile(const char *data);

/* Savegame serialization helpers */
void Q1_ED_WriteGlobals(qhandle_t f);
void Q1_ED_Write(qhandle_t f, q1_edict_t *ed);
void Q1_ED_Print(q1_edict_t *ed);

/* VM execution */
void Q1_PR_ExecuteProgram(q1_func_t fnum);
void Q1_PR_RunError(const char *fmt, ...) q_printf(1, 2);

/* Builtins table (defined in q1_pr_cmds.c) */
extern q1_builtin_t q1_pr_builtins[];
extern const int    q1_pr_numbuiltins;

/* Builtin parameter accessors */
#define Q1_G_FLOAT(o)       (q1_pr.globals[o])
#define Q1_G_INT(o)         (*(int32_t *)&q1_pr.globals[o])
#define Q1_G_EDICT(o)       Q1_PROG_TO_EDICT(Q1_G_INT(o))
#define Q1_G_EDICTNUM(o)    Q1_NUM_FOR_EDICT(Q1_G_EDICT(o))
#define Q1_G_VECTOR(o)      (&q1_pr.globals[o])
#define Q1_G_STRING(o)      Q1_PR_GetString(Q1_G_INT(o))
#define Q1_G_FUNCTION(o)    (*(q1_func_t *)&q1_pr.globals[o])

#define Q1_RETURN_EDICT(e)  (Q1_G_INT(Q1_OFS_RETURN) = Q1_EDICT_TO_PROG(e))

#ifdef __cplusplus
}
#endif
