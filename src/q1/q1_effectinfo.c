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

#include "q1/q1_effectinfo.h"
#include "common/common.h"
#include "common/files.h"
#include "common/zone.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define Q1_EFFECTINFO_MAX_EFFECTS   4096
#define Q1_EFFECTINFO_MAX_STAGES    16384

static q1_effect_def_t     *q1_eff_defs;
static int                  q1_eff_count;
static int                  q1_eff_cap;

static q1_effect_stage_t   *q1_eff_stages;
static int                  q1_eff_stage_count;
static int                  q1_eff_stage_cap;
static uint64_t             q1_eff_loaded_fs_gen = UINT64_MAX;
static bool                 q1_eff_loaded_ok = false;

void Q1_EffectInfo_Clear(void)
{
    Z_Freep(&q1_eff_defs);
    Z_Freep(&q1_eff_stages);
    q1_eff_count = 0;
    q1_eff_cap = 0;
    q1_eff_stage_count = 0;
    q1_eff_stage_cap = 0;
    q1_eff_loaded_fs_gen = UINT64_MAX;
    q1_eff_loaded_ok = false;
}

static const char *Q1_EffectInfo_StripNamespace(const char *name)
{
    if (!name) return "";
    if (!Q_strncasecmp(name, "effectinfo.", 11)) return name + 11;
    if (!Q_strncasecmp(name, "particles.", 10))  return name + 10;
    return name;
}

int Q1_EffectInfo_FindExact(const char *name)
{
    const char *bare = Q1_EffectInfo_StripNamespace(name);
    if (!bare[0]) return -1;
    for (int i = 0; i < q1_eff_count; i++) {
        if (!Q_stricmp(q1_eff_defs[i].name, bare)) {
            return i + 1; /* 1-based positive index */
        }
    }
    return -1;
}

static int Q1_EffectInfo_FindOrCreate(const char *name)
{
    const char *bare = Q1_EffectInfo_StripNamespace(name);
    if (!bare[0]) return -1;

    int existing = Q1_EffectInfo_FindExact(bare);
    if (existing > 0) return existing;

    if (q1_eff_count >= Q1_EFFECTINFO_MAX_EFFECTS) {
        return -1;
    }
    if (q1_eff_count >= q1_eff_cap) {
        int new_cap = q1_eff_cap ? (q1_eff_cap * 2) : 128;
        if (new_cap > Q1_EFFECTINFO_MAX_EFFECTS) new_cap = Q1_EFFECTINFO_MAX_EFFECTS;
        q1_eff_defs = Z_Realloc(q1_eff_defs, sizeof(*q1_eff_defs) * (size_t)new_cap);
        q1_eff_cap = new_cap;
    }

    q1_effect_def_t *def = &q1_eff_defs[q1_eff_count];
    memset(def, 0, sizeof(*def));
    Q_strlcpy(def->name, bare, sizeof(def->name));
    def->first_stage = -1;
    def->last_stage = -1;
    q1_eff_count++;
    return q1_eff_count;
}

static q1_effect_stage_t *Q1_EffectInfo_AddStage(int eff_index)
{
    if (eff_index <= 0 || eff_index > q1_eff_count) return NULL;
    if (q1_eff_stage_count >= Q1_EFFECTINFO_MAX_STAGES) return NULL;

    if (q1_eff_stage_count >= q1_eff_stage_cap) {
        int new_cap = q1_eff_stage_cap ? (q1_eff_stage_cap * 2) : 256;
        if (new_cap > Q1_EFFECTINFO_MAX_STAGES) new_cap = Q1_EFFECTINFO_MAX_STAGES;
        q1_eff_stages = Z_Realloc(q1_eff_stages, sizeof(*q1_eff_stages) * (size_t)new_cap);
        q1_eff_stage_cap = new_cap;
    }

    int sidx = q1_eff_stage_count++;
    q1_effect_stage_t *st = &q1_eff_stages[sidx];
    memset(st, 0, sizeof(*st));
    st->next_stage = -1;
    st->type = Q1_EFF_TYPE_ALPHA;
    st->color_min[0] = st->color_min[1] = st->color_min[2] = 255;
    st->color_max[0] = st->color_max[1] = st->color_max[2] = 255;
    st->alpha_min = 255.0f;
    st->alpha_max = 255.0f;
    st->alpha_fade = 512.0f;
    st->size_min = 1.0f;
    st->size_max = 1.0f;
    st->velocity_multiplier = 1.0f;

    q1_effect_def_t *def = &q1_eff_defs[eff_index - 1];
    if (def->first_stage < 0) {
        def->first_stage = sidx;
    } else {
        q1_eff_stages[def->last_stage].next_stage = sidx;
    }
    def->last_stage = sidx;
    def->num_stages++;
    return st;
}

static void Q1_ParseHexColor(const char *tok, byte out_rgb[3])
{
    if (!tok || !tok[0]) return;
    unsigned long v = strtoul(tok, NULL, 0);
    out_rgb[0] = (byte)((v >> 16) & 0xffu);
    out_rgb[1] = (byte)((v >> 8) & 0xffu);
    out_rgb[2] = (byte)(v & 0xffu);
}

static int Q1_SplitLineTokens(char *line, char *argv[], int max_args)
{
    int argc = 0;
    char *p = line;
    while (*p && argc < max_args) {
        while (*p && (unsigned char)*p <= ' ') p++;
        if (!*p) break;
        if (p[0] == '/' && p[1] == '/') break;
        if (*p == '"') {
            p++;
            argv[argc++] = p;
            while (*p && *p != '"') p++;
            if (*p == '"') *p++ = '\0';
        } else {
            argv[argc++] = p;
            while (*p && (unsigned char)*p > ' ') {
                if (p[0] == '/' && p[1] == '/') {
                    *p = '\0';
                    return argc;
                }
                p++;
            }
            if (*p) *p++ = '\0';
        }
    }
    return argc;
}

bool Q1_EffectInfo_ParseMemory(const char *text, size_t len)
{
    if (!text || !len) return false;

    int cur_eff = -1;
    q1_effect_stage_t *cur = NULL;
    int stages_added = 0;

    const char *p = text;
    const char *end = text + len;

    while (p < end) {
        const char *nl = p;
        while (nl < end && *nl != '\n' && *nl != '\r') nl++;
        size_t lsz = (size_t)(nl - p);

        char line[512];
        if (lsz >= sizeof(line)) lsz = sizeof(line) - 1;
        memcpy(line, p, lsz);
        line[lsz] = '\0';

        p = nl;
        while (p < end && (*p == '\n' || *p == '\r')) p++;

        char *argv[12];
        int argc = Q1_SplitLineTokens(line, argv, 12);
        if (argc <= 0) continue;

        const char *cmd = argv[0];
        if (!Q_stricmp(cmd, "effect")) {
            if (argc >= 2) {
                cur_eff = Q1_EffectInfo_FindOrCreate(argv[1]);
                cur = (cur_eff > 0) ? Q1_EffectInfo_AddStage(cur_eff) : NULL;
                if (cur) stages_added++;
            }
            continue;
        }
        if (!cur) continue;

        if (!Q_stricmp(cmd, "count") && argc >= 2) {
            cur->count = (float)atof(argv[1]);
        } else if (!Q_stricmp(cmd, "countabsolute") && argc >= 2) {
            cur->count_abs = (float)atof(argv[1]);
        } else if (!Q_stricmp(cmd, "trailspacing") && argc >= 2) {
            cur->trail_spacing = (float)atof(argv[1]);
        } else if (!Q_stricmp(cmd, "type") && argc >= 2) {
            if (!Q_stricmp(argv[1], "spark"))       cur->type = Q1_EFF_TYPE_SPARK;
            else if (!Q_stricmp(argv[1], "smoke"))  cur->type = Q1_EFF_TYPE_SMOKE;
            else if (!Q_stricmp(argv[1], "blood"))  cur->type = Q1_EFF_TYPE_BLOOD;
            else if (!Q_stricmp(argv[1], "bubble")) cur->type = Q1_EFF_TYPE_BUBBLE;
            else if (!Q_stricmp(argv[1], "static")) cur->type = Q1_EFF_TYPE_STATIC;
            else if (!Q_stricmp(argv[1], "decal"))  cur->type = Q1_EFF_TYPE_DECAL;
            else                                    cur->type = Q1_EFF_TYPE_ALPHA;
        } else if (!Q_stricmp(cmd, "color") && argc >= 2) {
            Q1_ParseHexColor(argv[1], cur->color_min);
            if (argc >= 3) Q1_ParseHexColor(argv[2], cur->color_max);
            else           memcpy(cur->color_max, cur->color_min, 3);
        } else if (!Q_stricmp(cmd, "alpha") && argc >= 2) {
            cur->alpha_min = (float)atof(argv[1]);
            cur->alpha_max = (argc >= 3) ? (float)atof(argv[2]) : cur->alpha_min;
            cur->alpha_fade = (argc >= 4) ? (float)atof(argv[3]) : 256.0f;
        } else if (!Q_stricmp(cmd, "size") && argc >= 2) {
            cur->size_min = (float)atof(argv[1]);
            cur->size_max = (argc >= 3) ? (float)atof(argv[2]) : cur->size_min;
        } else if (!Q_stricmp(cmd, "sizeincrease") && argc >= 2) {
            cur->size_increase = (float)atof(argv[1]);
        } else if (!Q_stricmp(cmd, "originoffset") && argc >= 4) {
            cur->origin_offset[0] = (float)atof(argv[1]);
            cur->origin_offset[1] = (float)atof(argv[2]);
            cur->origin_offset[2] = (float)atof(argv[3]);
        } else if (!Q_stricmp(cmd, "originjitter") && argc >= 4) {
            cur->origin_jitter[0] = (float)atof(argv[1]);
            cur->origin_jitter[1] = (float)atof(argv[2]);
            cur->origin_jitter[2] = (float)atof(argv[3]);
        } else if (!Q_stricmp(cmd, "velocityoffset") && argc >= 4) {
            cur->velocity_offset[0] = (float)atof(argv[1]);
            cur->velocity_offset[1] = (float)atof(argv[2]);
            cur->velocity_offset[2] = (float)atof(argv[3]);
        } else if (!Q_stricmp(cmd, "velocityjitter") && argc >= 4) {
            cur->velocity_jitter[0] = (float)atof(argv[1]);
            cur->velocity_jitter[1] = (float)atof(argv[2]);
            cur->velocity_jitter[2] = (float)atof(argv[3]);
        } else if (!Q_stricmp(cmd, "velocitymultiplier") && argc >= 2) {
            cur->velocity_multiplier = (float)atof(argv[1]);
        } else if (!Q_stricmp(cmd, "gravity") && argc >= 2) {
            cur->gravity = (float)atof(argv[1]);
        } else if (!Q_stricmp(cmd, "airfriction") && argc >= 2) {
            cur->air_friction = (float)atof(argv[1]);
        } else if (!Q_stricmp(cmd, "bounce") && argc >= 2) {
            cur->bounce = (float)atof(argv[1]);
        } else if (!Q_stricmp(cmd, "lightradius") && argc >= 2) {
            cur->light_radius = (float)atof(argv[1]);
        } else if (!Q_stricmp(cmd, "lightradiusfade") && argc >= 2) {
            cur->light_radius_fade = (float)atof(argv[1]);
        } else if (!Q_stricmp(cmd, "lightcolor") && argc >= 4) {
            cur->light_color[0] = (float)atof(argv[1]);
            cur->light_color[1] = (float)atof(argv[2]);
            cur->light_color[2] = (float)atof(argv[3]);
        } else if (!Q_stricmp(cmd, "blend") && argc >= 2) {
            cur->blend_add = !Q_stricmp(argv[1], "add");
        } else if (!Q_stricmp(cmd, "underwater")) {
            cur->underwater_only = true;
        } else if (!Q_stricmp(cmd, "notunderwater")) {
            cur->not_underwater = true;
        }
    }

    return stages_added > 0;
}

bool Q1_EffectInfo_LoadFromVFS(void)
{
    const uint64_t gen = FS_GetGeneration();
    if (q1_eff_loaded_fs_gen == gen) {
        return q1_eff_loaded_ok;
    }

    Q1_EffectInfo_Clear();
    q1_eff_loaded_fs_gen = gen;
    q1_eff_loaded_ok = false;

    static const char *const candidates[] = { "effectinfo.txt", "effectvanilla.txt" };
    for (size_t i = 0; i < q_countof(candidates); i++) {
        char *buf = NULL;
        int len = FS_LoadFile(candidates[i], (void **)&buf);
        if (buf && len > 0) {
            bool ok = Q1_EffectInfo_ParseMemory(buf, (size_t)len);
            FS_FreeFile(buf);
            if (ok) {
                q1_eff_loaded_ok = true;
                Com_DPrintf("Q1_EffectInfo: loaded %s (%d effects, %d stages)\n",
                            candidates[i], q1_eff_count, q1_eff_stage_count);
                return true;
            }
        } else if (buf) {
            FS_FreeFile(buf);
        }
    }
    return false;
}

int Q1_EffectInfo_Find(const char *name)
{
    const char *bare = Q1_EffectInfo_StripNamespace(name);
    if (!bare[0]) return -1;
    int idx = Q1_EffectInfo_FindExact(bare);
    if (idx > 0) return idx;
    /* Dynamically register unknown names so server & client share stable positive handles */
    return Q1_EffectInfo_FindOrCreate(bare);
}

const q1_effect_def_t *Q1_EffectInfo_Get(int index)
{
    if (index <= 0 || index > q1_eff_count) return NULL;
    return &q1_eff_defs[index - 1];
}

const q1_effect_stage_t *Q1_EffectInfo_GetStage(int stage_idx)
{
    if (stage_idx < 0 || stage_idx >= q1_eff_stage_count) return NULL;
    return &q1_eff_stages[stage_idx];
}

int Q1_EffectInfo_Count(void)
{
    return q1_eff_count;
}
