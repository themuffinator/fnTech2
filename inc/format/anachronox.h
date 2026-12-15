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

#pragma once

#include "shared/shared.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * ADAT Archive Container (Anachronox .dat)
 *   16-byte header:  "ADAT" (4B), uint32 dirofs, uint32 dirlen, uint32 version (9)
 *   144-byte entry:  char name[128], uint32 ofs, uint32 uncomp, uint32 comp, uint32 hash
 * ========================================================================= */

#define ANOX_ADAT_MAGIC       MakeLittleLong('A', 'D', 'A', 'T')
#define ANOX_ADAT_VERSION     9u
#define ANOX_ADAT_HEADER_SIZE 16u
#define ANOX_ADAT_ENTRY_SIZE  144u
#define ANOX_ADAT_NAME_LEN    128u

typedef struct {
    char     name[ANOX_ADAT_NAME_LEN];
    uint32_t filepos;
    uint32_t uncomp_len;
    uint32_t comp_len;
    uint32_t checksum;
} anox_adat_entry_t;

/* Return canonical virtual subdirectory prefix ("maps/", "textures/", etc.)
 * for known Anachronox root .dat archive basenames, or NULL if unprefixed. */
const char *Anox_AdatVirtualPrefix(const char *archive_filename);

/* Validate an ADAT header buffer (16 bytes) against total archive file_size. */
bool Anox_ValidateAdatHeader(const byte *hdr, uint64_t file_size,
                             uint32_t *out_dirofs, uint32_t *out_dirlen,
                             uint32_t *out_count);

/* Parse one 144-byte ADAT directory entry and validate bounds against file_size. */
bool Anox_ParseAdatEntry(const byte *rec, uint64_t file_size, anox_adat_entry_t *out);

/* Decompress a standard zlib stream (RFC 1950) into exact expected_len bytes. */
bool Anox_DecompressZlib(const byte *src, size_t src_len,
                         byte *dst, size_t expected_len);

/* =========================================================================
 * IBSP v38 Surface Flag Sanitization & Footstep Materials
 * ========================================================================= */

typedef enum {
    ANOX_MAT_DEFAULT = 0,
    ANOX_MAT_CARPET,
    ANOX_MAT_GRASS,
    ANOX_MAT_GRAVEL,
    ANOX_MAT_HOLLOW,
    ANOX_MAT_METAL,
    ANOX_MAT_SNOW,
    ANOX_MAT_STONE,
    ANOX_MAT_WOOD,
    ANOX_MAT_WATER
} anox_material_t;

/* Sanitize Anachronox BSP texinfo surface flags so Anachronox footstep/material
 * high bits never collide with Q2RE SURF_N64_* flags, clear SURF_NODRAW on sky
 * faces (e.g. whitendon/Sky 0x84), and mark clip/clear/null faces SURF_NODRAW. */
uint32_t Anox_SanitizeSurfFlags(uint32_t raw_flags, const char *texname);

/* Extract footstep material class from raw Anachronox BSP surface flags. */
anox_material_t Anox_MaterialFromSurfFlags(uint32_t raw_flags);

typedef struct {
    char            texname[64];
    anox_material_t material;
} anox_texinfo_entry_t;

typedef struct {
    anox_texinfo_entry_t *entries;
    size_t                count;
    size_t                capacity;
} anox_texinfo_table_t;

bool Anox_ParseTextureInfo(const char *text, size_t len, anox_texinfo_table_t *out);
void Anox_FreeTextureInfo(anox_texinfo_table_t *tbl);
anox_material_t Anox_LookupTextureMaterial(const anox_texinfo_table_t *tbl, const char *texname);

/* =========================================================================
 * ATD1 Procedural & Animated Texture Definitions (.atd)
 * ========================================================================= */

typedef enum {
    ANOX_ATD_UNKNOWN = 0,
    ANOX_ATD_ANIMATION,
    ANOX_ATD_INTERFORM,
    ANOX_ATD_WHITENOISE
} anox_atd_type_t;

typedef struct {
    anox_atd_type_t type;
    int             width;
    int             height;
    int             colortype;
    bool            bilinear;
    bool            clamp;
    char            primary_bitmap[MAX_QPATH];
    char            mother[MAX_QPATH];
    char            father[MAX_QPATH];
    char            palette[MAX_QPATH];
} anox_atd_desc_t;

/* Callback used by Anox_SynthesizeATD to decode a referenced PNG/TGA/PCX/BMP
 * file from VFS into newly allocated RGBA32 pixels (freed via free_fn). */
typedef bool (*anox_rgba_loader_fn)(const char *vpath, byte **out_rgba,
                                    int *out_w, int *out_h, void *user);
typedef void (*anox_rgba_free_fn)(void *ptr);

bool Anox_ParseATD(const char *text, size_t len, anox_atd_desc_t *out);

/* Synthesize RGBA32 pixels for an ATD1 descriptor (animation, interform, or whitenoise).
 * out_rgba is allocated with malloc_fn (or Z_Malloc if NULL). */
bool Anox_SynthesizeATD(const anox_atd_desc_t *desc,
                        anox_rgba_loader_fn loader,
                        anox_rgba_free_fn loader_free,
                        void *loader_user,
                        void *(*alloc_fn)(size_t),
                        byte **out_rgba,
                        int *out_w,
                        int *out_h,
                        bool *out_has_alpha);

/* Clean-room 8/24/32-bit Windows BMP decoder for GRAPHICS.dat / MD2 skins. */
bool Anox_DecodeBMP(const byte *raw, size_t raw_len,
                    void *(*alloc_fn)(size_t),
                    byte **out_rgba, int *out_w, int *out_h,
                    bool *out_has_alpha);

/* =========================================================================
 * MODELS.dat/entity.dat Table (classname -> model, scale, bbox, flags, seq)
 * ========================================================================= */

typedef struct {
    char   classname[64];
    char   model_path[MAX_QPATH];
    vec3_t scale;
    char   entity_type[32];
    vec3_t mins;
    vec3_t maxs;
    bool   noshadow;
    int    solidflag;
    float  walk_speed;
    float  run_speed;
    float  speed;
    int    lighting;
    int    blending;
    char   target_seq[32];
    char   spawn_seq[32];
    char   description[96];
} anox_entity_def_t;

typedef struct {
    anox_entity_def_t *defs;
    size_t             count;
    size_t             capacity;
    uint32_t          *hash_slots;
    size_t             hash_cap;
} anox_entity_table_t;

bool Anox_ParseEntityTable(const char *text, size_t len, anox_entity_table_t *out);
void Anox_FreeEntityTable(anox_entity_table_t *tbl);
const anox_entity_def_t *Anox_FindEntityDef(const anox_entity_table_t *tbl, const char *classname);

/* =========================================================================
 * OBJECTS.dat .gdb Database Parser (#object, #npc, #monster, #mystech)
 * ========================================================================= */

typedef struct {
    char  section[32];       /* "object", "npc", "monster", "mystech" */
    char  name[64];          /* header display name */
    char  classname[64];
    char  type[32];
    char  subtype[32];
    char  owner[32];
    char  color[32];
    char  desc[192];
    char  effect[128];
    char  damage[64];
    char  range_damage[64];
    char  battle_drop[160];
    char  use_description[128];
    int   buy_value;
    int   sell_value;
    int   maxhp;
    int   maxenergy;
    float xp_shares;
    float hp_multiplier;
    float dmg_multiplier;
} anox_gdb_object_t;

typedef struct {
    anox_gdb_object_t *items;
    size_t             count;
    size_t             capacity;
    uint32_t          *class_slots;
    uint32_t          *name_slots;
    size_t             hash_cap;
} anox_gdb_table_t;

bool Anox_ParseGdb(const char *text, size_t len, anox_gdb_table_t *out);
void Anox_FreeGdb(anox_gdb_table_t *tbl);
const anox_gdb_object_t *Anox_FindGdbByClass(const anox_gdb_table_t *tbl, const char *classname);
const anox_gdb_object_t *Anox_FindGdbByName(const anox_gdb_table_t *tbl, const char *name);

/* =========================================================================
 * GAMEFLOW.dat .ape Compiled Script Extractor (music + dialogue lines)
 * ========================================================================= */

typedef struct {
    uint32_t seq_id;         /* file * 10000 + num (e.g. 87:1231 -> 871231) */
    char     speaker[64];
    char     text[256];
} anox_ape_dialogue_t;

typedef struct {
    char                 level_music[MAX_QPATH];
    anox_ape_dialogue_t *dialogues;
    size_t               num_dialogues;
    size_t               cap_dialogues;
} anox_ape_data_t;

bool Anox_ParseApeSequenceKey(const char *seq_str, uint32_t *out_seq_id);
bool Anox_ParseApe(const byte *raw, size_t raw_len, anox_ape_data_t *out);
void Anox_FreeApe(anox_ape_data_t *ape);
const anox_ape_dialogue_t *Anox_FindApeDialogue(const anox_ape_data_t *ape, uint32_t seq_id);

/* =========================================================================
 * BATTLE.dat .bed Arena Encounter Parser
 * ========================================================================= */

typedef struct {
    vec3_t origin;
    vec3_t angles;
    float  radius;
    float  height;
    char   music[MAX_QPATH];
    bool   is_boss;
} anox_bed_arena_t;

bool Anox_ParseBed(const char *text, size_t len, anox_bed_arena_t *out);

#ifdef __cplusplus
}
#endif
