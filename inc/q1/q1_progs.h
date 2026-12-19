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
#include "q1/h2_defs.h"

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
#define Q1_LOCALSTACK_SIZE  8192
#define Q1_TEMP_STRINGS     64
#define Q1_TEMP_STRING_LEN  1024
#define Q1_MAX_QC_FILES     32
#define Q1_MAX_QC_TOKENS    64

typedef struct {
    bool            used;
    int             mode;       // 0 = read, 1 = append, 2 = write
    qhandle_t       handle;
    char            *read_buf;  // full file buffer for FS_MODE_READ (works inside PAKs too)
    size_t          read_len;
    size_t          read_pos;
} q1_qc_file_t;

typedef struct {
    int             s;
    q1_dfunction_t  *f;
} q1_prstack_t;

typedef struct {
    int32_t     self;
    int32_t     other;
    int32_t     world;
    int32_t     time;
    int32_t     frametime;
    int32_t     newmis;
    int32_t     force_retouch;
    int32_t     mapname;
    int32_t     startspot;
    int32_t     deathmatch;
    int32_t     randomclass;
    int32_t     coop;
    int32_t     teamplay;
    int32_t     serverflags;
    int32_t     total_secrets;
    int32_t     total_monsters;
    int32_t     found_secrets;
    int32_t     killed_monsters;
    int32_t     parm[Q1_NUM_SPAWN_PARMS];
    int32_t     v_forward;
    int32_t     v_up;
    int32_t     v_right;
    int32_t     trace_allsolid;
    int32_t     trace_startsolid;
    int32_t     trace_fraction;
    int32_t     trace_endpos;
    int32_t     trace_plane_normal;
    int32_t     trace_plane_dist;
    int32_t     trace_ent;
    int32_t     trace_inopen;
    int32_t     trace_inwater;
    int32_t     msg_entity;
    int32_t     cycle_wrapped;
    int32_t     cl_playerclass;
    /* HexenWorld / Siege optional globals (-1 if absent) */
    int32_t     dmMode;
    int32_t     max_players;
    int32_t     defLosses;
    int32_t     attLosses;
    int32_t     damageScale;
    int32_t     meleeDamScale;
    int32_t     shyRespawn;
    int32_t     spartanPrint;
    int32_t     manaScale;
    int32_t     tomeMode;
    int32_t     tomeRespawn;
    int32_t     w2Respawn;
    int32_t     altRespawn;
    int32_t     fixedLevel;
    int32_t     autoItems;
    int32_t     easyFourth;
    int32_t     patternRunner;
    int32_t     exp_mult;
    q1_func_t   fn_ClassChangeWeapon;
    q1_func_t   fn_ClientReEnter;
    q1_func_t   fn_SmitePlayer;
} h2_global_ofs_t;

typedef struct {
    int         drawflags;
    int         abslight;
    int         scale;
    int         hull;
    int         movechain;
    int         chainmoved;
    int         playerclass;
    int         level;
    int         intelligence;
    int         wisdom;
    int         strength;
    int         dexterity;
    int         bluemana;
    int         greenmana;
    int         experience;
    int         cnt_artifacts[H2_NUM_ARTIFACTS];
    int         artifact_active;
    int         artifact_low;
    int         cameramode;
    int         hasted;
    int         inventory;
    int         rings_active;
    int         rings_low;
    int         armor[4];
    int         ring_t[4];
    int         puzzle_inv[8];
    int         max_mana;
    int         friction;
    int         idealroll;
    int         light_level;
    int         flags2;
    int         rings;
    int         thingtype;
    /* HexenWorld / Siege optional entity fields (-1 if absent) */
    int         siege_team;
    int         has_portals;
    int         wpn_sound;
    int         next_playerclass;
    int         targAng;
    int         targPitch;
    int         targDist;
    int         hoverz;
    int         string_index;
    int         artifact_flags;
} h2_field_ofs_t;

typedef struct {
    q1_dprograms_t      *progs;
    q1_dfunction_t      *functions;
    char                *strings;
    int                 strings_size;
    q1_ddef32_t         *globaldefs;
    q1_ddef32_t         *fielddefs;
    q1_dstatement32_t   *statements;
    q1_globalvars_t     *global_struct;
    float               *globals;
    bool                is_32bit;
    bool                is_hexen2;
    bool                is_qw;
    bool                is_hw;
    int32_t             qw_newmis;
    q1_globalvars_t     h2_shadow_globals;
    h2_global_ofs_t     h2_g;
    h2_field_ofs_t      h2_f;
    uint32_t            h2_info_plaque[2];

    int                 edict_size;     // power-of-2 bytes per q1_edict_t slot
    uint32_t            edict_mask;     // edict_size - 1
    uint32_t            edict_shift;    // log2(edict_size)
    bool                operands_validated; // true if all non-jump statement operands are in-range
    uint16_t            crc;

    /* Known dynamic/engine/zoned strings table (64-bit safe negative string_t indices) */
    char                **known_strings;
    byte                *known_zoned;   // 1 if allocated via strzone
    int                 *known_free_stack;
    int                 known_free_top;
    int                 num_known_strings;
    int                 max_known_strings;
    int                 *known_str_hash;
    uint32_t            known_str_hash_cap;

    /* Open-addressed symbol lookup tables (O(1) Q1_ED_FindField/Global/Function) */
    int                 *field_hash;
    uint32_t            field_hash_cap;
    int                 *global_hash;
    uint32_t            global_hash_cap;
    int                 *func_hash;
    uint32_t            func_hash_cap;

    /* Optional mod field offsets (-1 if absent in progs.dat) */
    int                 ofs_alpha;
    int                 ofs_scale;
    int                 ofs_items2;     // Hipnotic/Rogue secondary items global/field
    int                 ofs_colormod;   // DP_ENT_COLORMOD (vec3)
    int                 ofs_glow_size;  // DP_ENT_GLOW (float)
    int                 ofs_glow_color; // DP_ENT_GLOW (float palette index)
    int                 ofs_gravity;    // per-entity gravity multiplier
    int                 ofs_modelflags; // optional modelflags override
    int                 ofs_pitch_speed; // optional pitch_speed for changepitch
    int                 ofs_weaponskin; // optional weaponskin for first-person vm->skinnum (#99)
    int                 ofs_maxspeed;   // QuakeWorld per-player maxspeed field
    int                 ofs_lastruntime; // QuakeWorld qwprogs.dat lastruntime field

    /* Optional mod callback function indices (0 if absent) */
    q1_func_t           fn_SV_ParseClientCommand;
    q1_func_t           fn_SpectatorConnect;
    q1_func_t           fn_SpectatorThink;
    q1_func_t           fn_SpectatorDisconnect;

    /* Pre-resolved active builtin dispatch table for loaded progs */
    q1_builtin_t        *active_builtins;
    byte                *active_builtin_sync;
    int                 active_numbuiltins;
    bool                active_has_sync;

    /* VM execution state */
    q1_prstack_t        stack[Q1_MAX_STACK_DEPTH];
    int                 depth;
    int32_t             localstack[Q1_LOCALSTACK_SIZE];
    int                 localstack_used;
    bool                trace;
    q1_dfunction_t      *xfunction;
    int                 xstatement;
    int                 argc;

    /* Scratch ring buffer for temporary string returns (ftos/vtos/strcat/sprintf) */
    char                temp_strings[Q1_TEMP_STRINGS][Q1_TEMP_STRING_LEN];
    int                 temp_string_idx;

    /* tokenize / tokenizebyseparator state (DP_QC_STRING_FUNCTIONS / DP_QC_TOKENIZEBYSEPARATOR) */
    char                tok_buf[4096];
    const char          *tok_argv[Q1_MAX_QC_TOKENS];
    int                 tok_start[Q1_MAX_QC_TOKENS];
    int                 tok_end[Q1_MAX_QC_TOKENS];
    int                 tok_argc;

    /* Sandboxed FRIK_FILE handle table (closed automatically on Q1_PR_Shutdown) */
    q1_qc_file_t        files[Q1_MAX_QC_FILES];
} q1_pr_state_t;

extern q1_pr_state_t q1_pr;

/* Lifecycle */
bool Q1_PR_LoadProgsFromMemory(const byte *raw, size_t len);
bool Q1_PR_LoadProgs(const char *filename);
void Q1_PR_Shutdown(void);

/* 64-bit-safe string handles */
const char *Q1_PR_GetString(q1_string_t num);
q1_string_t Q1_PR_SetEngineString(const char *s);
q1_string_t Q1_PR_TempString(const char *s);
q1_string_t Q1_PR_AllocString(int buffer_length, char **out_ptr);
q1_string_t Q1_PR_NewString(const char *src);
q1_string_t Q1_PR_ZoneString(const char *src);
void        Q1_PR_UnzoneString(q1_string_t num);

/* Extension registry & sandboxed FRIK_FILE path validation */
bool        Q1_PR_HasExtension(const char *name);
bool        Q1_PR_ValidateFrikPath(const char *rel, char *out_vfs, size_t out_sz);
void        Q1_PR_CloseAllFiles(void);

/* Edict conversion helpers (QuakeC uses byte offsets from edicts base) */
q1_edict_t *Q1_EDICT_NUM(int n);
int         Q1_NUM_FOR_EDICT(const q1_edict_t *e);
q1_edict_t *Q1_PROG_TO_EDICT(int32_t e);
int32_t     Q1_EDICT_TO_PROG(const q1_edict_t *e);

/* Edict & field lookup */
q1_edict_t *Q1_ED_Alloc(void);
void        Q1_ED_Free(q1_edict_t *ed);
void        Q1_ED_ClearEdict(q1_edict_t *e);
q1_ddef32_t *Q1_ED_FindField(const char *name);
q1_ddef32_t *Q1_ED_FindGlobal(const char *name);
q1_dfunction_t *Q1_ED_FindFunction(const char *name);
q1_eval_t  *Q1_GetEdictFieldValue(q1_edict_t *ed, int field_ofs);
bool        Q1_ED_ParseEpair(void *base, const q1_ddef32_t *key, const char *s);
const char *Q1_ED_ParseEdict(const char *data, q1_edict_t *ent);
const char *Q1_ED_ParseGlobals(const char *data);
void        Q1_ED_LoadFromFile(const char *data);

/* Opt-in CRC-verified built-in map fixes (sv_map_fixes 1; #74).
 * Retail entity-string CRC-16/CCITT values observed directly from retail id1/PAK1.PAK:
 *   dm2.bsp  ("Claustrophobopolis", 17848 chars): 0xc67c (missing worldspawn.sounds = 5)
 *   e4m7.bsp ("Azure Agony",        38716 chars): 0xe155 (t80/t81/t82 origins 4u too high) */
#define Q1_MAPFIX_CRC_DM2   0xc67cu
#define Q1_MAPFIX_CRC_E4M7  0xe155u

bool Q1_ApplyMapFixToEdict(const char *mapname, uint16_t ent_crc,
                           bool map_fixes_enabled,
                           const char *classname, const char *targetname,
                           float *sounds, vec3_t origin);

/* Savegame serialization helpers */
void Q1_ED_WriteGlobals(qhandle_t f);
void Q1_ED_Write(qhandle_t f, q1_edict_t *ed);
void Q1_ED_Print(q1_edict_t *ed);

/* VM execution */
void Q1_PR_ExecuteProgram(q1_func_t fnum);
void Q1_PR_RunError(const char *fmt, ...) q_printf(1, 2);

/* Builtins tables (defined in q1_pr_cmds.c, h2_pr_cmds.c, qw_pr_cmds.c, and hw_pr_cmds.c) */
extern q1_builtin_t q1_pr_builtins[];
extern const int    q1_pr_numbuiltins;
extern q1_builtin_t h2_pr_builtins[];
extern const int    h2_pr_numbuiltins;
extern q1_builtin_t qw_pr_builtins[];
extern const int    qw_pr_numbuiltins;
extern q1_builtin_t hw_pr_builtins[];
extern const int    hw_pr_numbuiltins;

/* Hexen II global shadow sync & entity field helpers */
void        Q1_PR_SyncH2GlobalsIn(void);
void        Q1_PR_SyncH2GlobalsOut(void);
float       H2_E_GetFloat(const q1_edict_t *ed, int field_ofs, float def_val);
void        H2_E_SetFloat(q1_edict_t *ed, int field_ofs, float val);
int32_t     H2_E_GetInt(const q1_edict_t *ed, int field_ofs);
void        H2_E_SetInt(q1_edict_t *ed, int field_ofs, int32_t val);
const char *H2_E_GetString(const q1_edict_t *ed, int field_ofs);

/* Shared helpers exported by q1_pr_cmds.c for h2_pr_cmds.c */
q1_builtin_t Q1_PR_GetCoreBuiltin(int num);
sizebuf_t   *Q1_PR_WriteDest(int dest);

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
